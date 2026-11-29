# DEV.md

Implementation notes: MAME refs, non-obvious gotchas, pinned smoke
tests. Orientation + memory map + profile table → `CLAUDE.md`. User
walkthrough → `README.md`. Fix history + rationale → `CHANGELOG.md`.

Convention: the silicon is the reference, and every hardware claim carries
its evidence grade and source — `[A]` measured … `[F]` unknown, the table
and the rules are in `CLAUDE.md` § Conventions. MAME is one grade-D source
among several: a MAME citation names its revision (tag or commit), and it
never overrules a datasheet, a ROM or a measurement. Older sections still
carry bare `file:line` MAME references from before that rule; the standing
audit `docs/audits/BRIEF-parite-amont.md` pins them a subsystem at a time.

## Table of contents

- [CPU](#cpu) · [Z80 core](#z80-core-z80hcpp--softcardcpm-phase-1) · [SoftCard Z80](#softcard-z80-softcardz80hcpp--cpm-phase-2) · [SoftCard II](#softcard-ii-softcardiicard) · [Applicard / Premium SoftCard](#z80-cards-with-their-own-ram-applicard-premium-softcard) · [Saturn 128K](#saturn-128k-saturncard) · [Videx UltraTerm](#videx-ultraterm-videxultratermcard)
- [Memory](#memory)
- [Display](#display)
- [Audio](#audio) · [Mockingboard](#mockingboard) · [AY Keyboard](#ay-keyboard-srcaykeys-pom2aykeyshost-mainwindow_aykeyscpp) · [Floppy mechanical sounds](#floppy-mechanical-sounds)
- [TransWarp](#transwarp-applied-engineering) · [Zip Chip](#zip-chip-cpu-socket-zipchip) · [FASTChip //e](#fastchip-e-cpu-socket-fastchip)
- [Slot bus & IRQ aggregation](#slot-bus--irq-aggregation)
- [Storage](#storage) · [ProDOSHardDiskCard](#prodosharddiskcard-hdv--synthetic-block-model) · [CffaCard](#cffacard-cffa-20--mame-faithful-ide) · [SmartPortCard](#smartportcard-e-liron-class)
- [IWM (//c+ on-board)](#iwm-c-on-board)
- [SmartPort 3.5" stack](#smartport-35-stack)
- [Peripherals](#peripherals) · [SSC](#super-serial-card-slot-2--telnet-bridge) · [4play](#4play-fourplaycard) · [Workstation Card](#apple-ii-workstation-card-workstationcard) · [Z8530 SCC](#zilog-z8530-scc-scc8530device) · [Network backends](#network-backends) · [Uthernet I](#uthernet-i-cs8900a) · [Uthernet II](#uthernet-ii-w5100) · [ClockCard](#prodos-clock-card-slot-4) · [MouseCard](#mouse-card) · [Joystick / paddles](#joystick--paddles)
- [UI (ImGui)](#ui-imgui) · [Logging](#logging-loggerh)
- [Host control center](#host-control-center-slot-configuration--floppy-emu)
- [Profile switching internals](#profile-switching-internals)
- [CLI (CliDispatcher)](#cli-clidispatcher)
- [Clock & threading](#clock--threading)
- [Package payload](#package-payload--packagingbundlemanifest)
- [WebAssembly (browser build)](#webassembly-browser-build)
- [Performance & profiling](#performance--profiling)

## CPU

**The undocumented NMOS opcodes compute their results** *(2026-10-21)*.
`M6502_Undoc.cpp`: SLO/RLA/SRE/RRA/SAX/LAX/DCP/ISC in every addressing mode,
ANC/ALR/ARR (decimal BCD fix included)/ANE/LXA/SBX/USBC #imm, and the
unstable SHA/SHX/SHY/TAS (value ANDed with base-high + 1, the high byte of
the address replaced by it on a page cross) and LAS. ANE/LXA OR the
accumulator with the magic $EE first. One template per addressing mode,
installed over the NMOS table by `installNmosUndocumented()`; RRA/ISC go
through `adcValue`/`sbcValue`, so the address is read once. **All 66 files
of the Tom Harte `6502/v1` set pass, 660 000 vectors** — registers, flags,
memory and cycles — and fifteen of them (one per family) joined the
curated ctest manifest. The two paragraphs below are history: the cycle
counts they settled are the ones kept, and the RMW / store forms now write.
Only the twelve JAMs are left unmodelled beyond halting.

**Undocumented NMOS opcodes cost what the silicon costs** *(2026-09-08, bug
hunt #5)*. They stay length-correct NOPs (no SLO/RLA/…/LAX semantics — MAME
`om6502.lst` has them, nothing in the corpus needs the results), but the
generic `Unoff2` / `Unoff3` (3 / 5 cycles) undershot some fifty of them by
1-5: the `$x3` RMW column is 8, `$x7` zp 5 and zp,X 6, `$xF` abs 6 and
abs,X 7, the `$xB` abs,Y RMWs 7, while SAX/LAX (`$83/$97/$8F/$AF/$B7`) are the
cheap 4-6 and `$B3` / `$BB` / `$BF` pay the page-cross penalty (5+p / 4+p).
Totals from the Tom Harte 6502 corpus (all 256 × 10 000 vectors were swept;
every documented opcode on both cores already matched registers, flags,
memory and cycles). `setCpuMode` mapped them through `UnoffZp5` / `UnoffZpX6`
/ `UnoffInd6` / `UnoffInd8` / `UnoffIndY5` / `UnoffAbs6` / `UnoffAbs7` /
`UnoffAbsY` (since replaced by the `Undoc*` templates
`installNmosUndocumented()` installs); `$9B` TAS is genuinely 5 and `$BB` must not be re-clobbered by
the `$xB` block. Pinned in `cpu_cycle_count`. Settled the same day: the Tom Harte corpus
says 65C02 `$5C` is 4 cycles, but the WDC W65C02S datasheet's opcode matrix
(Table 5-2) lists it as 3 bytes, **8** cycles and MAME's `ow65c02.lst`
counts the same — POM2 keeps 8, and the corpus is the outlier there. No
Apple II software runs it either way.

**The undocumented READ forms touch the bus** *(2026-09-09, bug hunt #14)*.
"Length- and cycle-correct NOP" is the *result*; the bus cycle is not,
and on an Apple II the effective address can be a soft switch (`NOP $C030`,
`LAX $C0EC`, `NOP $C083,X` on the NMOS core; `$DC`/`$FC` read on the 65C02
too — W65C02S table 5-2, MAME `nop_c_aba`).
The read forms — `$0C`, the six `NOP abs,X`, `LAX abs`/`abs,Y`, `LAS`,
`LAX (zp),Y` and `LAX (zp,X)` — now fetch their operand and read the EA,
the indexed ones emitting the NMOS page-cross dummy read their documented
siblings emit; `$8F SAX abs` and `$A3 LAX (zp,X)` got their own
placeholders (then `UnoffAbsSt`, `UnoffInd6R`; `Undoc*` templates today) because they shared a slot with
the opposite bus direction. Cycle counts do not move (asserted per case).
Deliberately still silent, asserted in the pin: the store forms (SAX/AHX,
TAS/SHY/SHX) and the RMW forms (SLO/RLA/SRE/RRA/DCP/ISC) — their bus cycle
is a *write* whose value comes from semantics POM2 does not model, and a
wrong byte in RAM is worse than none. Pinned by `cpu_undoc_bus_access`
(speaker-toggle witness, as `cpu_nmos_index_dummy_read`). Cleared in the
same pass: all 256 opcodes × both cores for cycles (with and without a
page cross) and lengths against hand-entered MOS and W65C02S tables, the
`$C0xx` bus traces (RMW double write NMOS / double read CMOS, the indexed
dummy reads, `JMP ($xxFF)` on both), IRQ/NMI/BRK/reset timing and flags,
decimal mode on both, the Z80's interrupt layer (HALT+IM1/NMI/IM2, RETN,
the EI shadow, R) and the SoftCard's translation and DMA hand-over.
Reported then: `$CB`/`$DB` were WAI/STP on POM2's CMOS table and `WAI`
fell through after three cycles — both since settled (the Apple's 65C02 now
runs the NCR table, where `$CB`/`$DB` are 1-cycle NOPs, see below; `WAI`
waits since 2026-10-24, MEMORY-004). Still true: `getCycleCountNow()` over-reads by the last
instruction's cycles between steps (harmless to its mid-instruction
callers, ≤14 cycles once for the Mockingboard/Phasor reset anchors).
The DMA-release debugger defect from the same report was corrected on
2026-10-20: `runCpuSlice` routes the remaining 6502 budget through the common
hook/hit reconciliation and stop check. `debugger` covers the stop, toolbar
resume and cancelled-transient hook detachment after hand-back.

Full NMOS 6502 + 65C02 (STZ / BRA / INA / DEA / PHX-PLY / BIT-imm /
TSB / TRB / JMP (abs,X), zp-indirect). **Two 65C02 tables**: the
Rockwell/WDC superset (RMB/SMB/BBR/BBS, `WAI` waits for an interrupt, `STP`
halts until reset) is what a bare `M6502` runs and what a TransWarp's own
65C02 runs (`cmosSubstitute_`); the emulated Apple runs the **NCR** part —
`EmulationController` and `Pom2Core` call `setNcr65C02(true)`, and
`applyDispatch` turns `$x7`/`$xF`/`$CB`/`$DB` into 1-byte, 1-cycle NOPs
([B] //c Technical Reference, Appendix A, NCR 65C02 data sheet; see
[§ Debugger](#debugger-debuggerhcpp-debugger_imgui)). Klaus Dormann clean.
`setCpuMode(NMOS)` restores the twelve NMOS JAMs to halt (the reserved
$02/$22/$42/$62 and the eight (zp) opcodes $12/$32/…/$F2), re-points
`$5C/$DC/$FC` to `UnoffAbsX` (page-cross penalty), then
`installNmosUndocumented()` (`M6502_Undoc.cpp`) installs the undocumented
opcodes with their results — the eight $xB-column immediates
($0B/$2B/$4B/$6B/$8B/$AB/$CB/$EB) are ANC/ANC/ALR/ARR/ANE/LXA/SBX/USBC, no
longer 2-byte NOPs. 65C02 undoc-NOP cycles: imm=2, zp,X=4,
abs,X=4, zp=3 ($5C left at 8). Pinned: `cmos_6502_smoke_test`,
`klaus_65c02_extended_test` (PASSES @ `$24F1`),
`cpu_cycle_count_test`. `setProgramCounter()` is the Klaus harness
back-door.

**Interrupt sampling is instruction-granular (owned deviation).** Real
silicon samples IRQ/NMI in an instruction's penultimate cycle, and
`CLI` / `SEI` / `PLP` commit their new I flag *after* that point — so an
IRQ pending across a `CLI` is taken one instruction later than naive
reading suggests, and `SEI` cannot cancel an already-sampled interrupt.
MAME's `m6502` reproduces this by inhibiting interrupts for one
instruction after those opcodes. POM2 tests the I flag at the
instruction boundary in `step()`, so in the `CLI` case it vectors one
instruction **early**. This is structural: `step()` charges `cycles` to
`advanceCycles` in a single lump, so there is no penultimate cycle to
sample at — modelling it means a cycle-stepped core. Neither Klaus nor
Tom Harte drives the interrupt lines, so nothing pins it. Impact is
confined to software counting cycles through an IRQ entry; the corpus
titles depend on the VIA/timer period instead. Not to be confused with
the VIA `syncToCpuCycle` one-instruction over-count (fixed 2026-05-25,
see [Lazy timer sync](#mockingboard)).

### Upstream state of the CPU tables, as of 2026-11-01

The parity audit (`docs/audits/parite-ow65c02-2026-11-01.md`) found POM2's
`ow65c02.lst` / `om6502.lst` citations numbered **without blank lines** — a
systematic offset, not drift — and no pin. What the core actually follows:

| Upstream file | Revision followed | Taken | Deliberately NOT taken |
|---|---|---|---|
| `ow65c02.lst` | `370d8dffb7` (= `mame0287` = `master`) | decimal ADC/SBC +1 cycle with valid N/Z; RMW read-read-write; `JMP (a)` 6 cycles, `JMP (a,X)` 6; `BIT #imm` Z only; TRB/TSB; D cleared by BRK/IRQ/NMI/RESET; NMI chosen in `brk_c_imp`; `nop_c_imp` 1 cycle, `nop_c_aba` 8; WAI/STP and the Rockwell bits (superset table only) | the dummy read at the *invalid* address on an indexed page cross (**AMONT FAUX 1**: the 65C02 re-reads the base, not the wrong page — [B] data sheet); shift RMW abs,X fixed at 7 cycles with three reads (**AMONT FAUX 2**: 6 cycles, two reads on the chip; MAME `82c9bfb6bb` says "page boundaries do not figure into cycle timings for indexed modes"); `nop_c_abx` reading `base+X` (POM2 = AppleWin, unsettled); `JMP (a)`/`(a,X)` dummy reads (unmodelled, latent) |
| `om6502.lst` | `6e04a8591e` (= `mame0287`); `master` `e59c49eb85` is bus-neutral (probed) | NMOS: RMW read-write-write, indexed dummy reads, undocumented opcodes, the `JMP ($xxFF)` bug | its `sta_idy` as reused by MAME's 65C02 table, which reads the target before writing it (**AMONT FAUX 3**, PLAUSIBLE: Sather 4-23 and the hoglet captures were relayed, not re-read); IRQ sampled on the penultimate cycle and the NMOS BRK/NMI hijack — **WANTED** (§ CPU, "instruction-granular") |
| `dw65c02.lst` | `mame0287` = `master` | the NCR table: `$x3`/`$x7`/`$xB`/`$xF`, `$CB`, `$DB` = `nop_c_imp` | — |
| `w65c02.cpp` | `370d8dffb7` | `do_sbc_cd` | — |

The three `AMONT FAUX` are against MAME's Apple 65C02 table; the core is
right and must not be "aligned". The one bug that slice found is in the
debugger, not the core: its disassembler and assembler decoded a
Rockwell/WDC 65C02 on the NCR part Apple shipped — fixed 2026-11-01, the
listing now follows `M6502::instructionSet()` ([§ Debugger](#debugger-debuggerhcpp-debugger_imgui)).

### Tom Harte 65x02 ProcessorTests (cycle-exact gate)

`tomharte_cpu_test <nmos|cmos> <dir>` runs Tom Harte's
[SingleStepTests/65x02](https://github.com/SingleStepTests/65x02) — 10 000
randomised single-instruction vectors per opcode, each pinning full
register+memory state + the architectural cycle count (hand-rolled JSON
scanner, no vendored lib). The core is **instruction-stepped** (`run(1)` = one
opcode) and `Memory::memRead/Write` are **non-virtual** (no per-cycle bus
hook), so we validate **final A/X/Y/SP/PC + RAM + cycle count ==
`len(cycles[])`** — the 6 architectural P flags only (B/unused are phantom,
caught indirectly via stack RAM). This is exactly the timing-bug class
`cpu_cycle_count_test` was built for, generalised to every opcode × 10 000
states.

Results below are **full 256-opcode** sweeps of both variants
(`tests/fetch_tomharte.sh <variant> <dir> --all`), not just the gated subset.
These are matching corpus files, not a count of documented instructions or
proof of per-access bus ordering; passing NMOS files include unofficial NOPs:

- **NMOS 6502** (`6502/v1`): **244 of 256 opcode files pass** — every
  documented opcode (decimal ADC/SBC and the NMOS `JMP (ind)` page bug
  included), the undocumented NOPs, and since 2026-10-21 the 66 undocumented
  opcodes with results (SLO/RLA/SRE/RRA/SAX/LAX/DCP/ISC/ANC/ALR/ARR/XAA/SBX/
  SHY/SHX/TAS/LAS…, see the top of this section). The **12 JAMs** are the only
  files left: POM2 halts on them and models nothing beyond that.
- **WDC 65C02** (`wdc65c02/v1` — the only published variant with Rockwell bit
  ops AND WAI/STP, = POM2's *superset* table, the one a bare `M6502` runs;
  the Apple itself runs the NCR subset): **100% on 255 of 256 opcodes**
  (2 530 000 vectors), decimal SBC included — see the interdigit-carry fix
  below. `69` (ADC) is silicon-exact on both CPUs.
- **`$5C` is the one remaining CMOS divergence, and it is deliberate**: POM2
  charges 3 bytes / **8 cycles**. [B] WDC W65C02S data sheet, Table 5-2 (opcode
  matrix): 3 bytes, 8 cycles. [D] MAME `ow65c02.lst` `nop_c_aba` @ `370d8dffb7`
  (7 `read_pc()` + `prefetch()`) agrees. All three of Harte's 65C02 variants
  say 4 cycles, but that corpus is [D] too — generated from "an implementation
  that conforms to available documentation" (upstream README), not from
  silicon — and a D never overrules a B. So `5c : 0/10000` in a full CMOS
  sweep is expected, not a regression. Still [F] for the part Apple shipped:
  the W65C02S table is WDC's, not NCR's; a run of `$5C` on a real //c or
  enhanced //e would settle it (no Apple II software executes it).

**Decimal SBC is CPU-part-specific** (fixed 2026-07-30). The WDC 65C02 lets
the low nibble's `-6` decimal adjustment **borrow into the high nibble** —
MAME names it in `w65c02.cpp:28-46` (`do_sbc_cd`): *"SBC allows interdigit
carry from decimal adjustment on 65C02"*. It packs both nibble differences
first, then applies `-6`/`-$60` to the whole byte; the NMOS part corrects each
nibble in isolation and never propagates that borrow, so **the two parts return
different accumulators for the same operands**. POM2 applied the NMOS rule on
both, costing ~3.4% of every decimal SBC addressing mode
(`e1,e5,e9,ed,f1,f2,f5,f9,fd` — not just `e9`). `M6502::SBC` now branches on
`cpuMode`. Divergence is confined to invalid BCD digits, so no correct-software
behaviour changes. Pinned by `decimal_sbc_cmos` — which carries corpus vectors
inline, so it gates the rule without the 1.4 GB download.

**Harness gotcha (fixed 2026-07-30):** `runVector` re-arms the CPU's KIL/JAM +
STP `halted` latch per vector. `step()` short-circuits before the opcode fetch
while it is set and only a reset clears it, so a single vector landing on an
NMOS JAM ($02/$12/$22/…) or a CMOS STP ($DB) used to freeze the shared CPU for
**every later vector in the run** — a full NMOS sweep scored 20 000/2 560 000
because file `02` poisoned the other 254. Curated-subset runs never noticed
(no JAM opcode is in the manifest).

**WAI waits on the same latch** *(2026-10-24, MEMORY-004)*. `WAI` sets
`halted` plus `waiting_`; `step()`'s halted branch — the one test the hot path
already makes — lifts it when NMI or any IRQ source is asserted and falls into
the normal interrupt poll: NMI or an unmasked IRQ vectors, a masked IRQ
resumes after the WAI ([D] MAME `ow65c02.lst:875-881` `wai_imp` @ `mame0287`). It used to fall through
after three cycles. A snapshot stores `M6502::haltCode()` — 0 running, 1
STP/KIL, 2 WAI — in the byte that was a bool, so an older reader sees a
waiting CPU as halted. `bench_identity` unchanged; pinned in
`cpu_cycle_count`.

Five real decimal bugs the suite surfaced + fixed in `M6502::ADC/SBC` — all
**provably identical for valid BCD**, only invalid-digit edge cases change
(cpu_cycle_count_test's decimal-SBC-V pin + Klaus stay green):
0. SBC applied the NMOS nibble-isolated correction on CMOS too, dropping the
   WDC interdigit borrow (see above). Fix: branch on `cpuMode`, CMOS follows
   MAME `do_sbc_cd`.
1. ADC low nibble `tmp+6` overflowed bit 5 on invalid digits → high nibble took
   `$20` not the `$10` carry. Fix `((tmp+6)&0x0F)+0x10`.
2. ADC decimal carry tested `tmp & 0x100`, but the `+$60` high fix can push the
   sum to bit 9 (`$240`). Fix `tmp >= 0x100`.
3. ADC CMOS V was forced to binary-overflow; WDC keeps the high-nibble-sum V.
4. SBC low nibble `tmp-6` left bit 4 (the borrow the high nibble reads)
   un-repacked. Fix `((tmp-6)&0x0F)-0x10`.

Gate: curated SHA-256-pinned subset (`tests/tomharte_*.manifest`); the
configure-time download is gated behind `-DPOM2_FETCH_TOMHARTE=ON` (default OFF
— full corpus is ~1.4 GB/CPU). `tests/fetch_tomharte.sh <variant> <dir>` pulls
a full 256-opcode variant for exhaustive runs. Pinned: `tomharte_6502`,
`tomharte_65c02`, `decimal_sbc_cmos`.

> **`tomharte_6502` / `tomharte_65c02` report `Passed` in 0.00 s when
> `POM2_FETCH_TOMHARTE` is OFF** — with no corpus on disk the harness soft-skips
> (exit 0) so CI without network stays green. A green tick from those two names
> therefore does **not** mean the CPU was validated; check the elapsed time, or
> configure with `-DPOM2_FETCH_TOMHARTE=ON`. `decimal_sbc_cmos` and
> `cpu_cycle_count` carry their vectors inline and always really run.

### Z80 core (`Z80.h/.cpp` — SoftCard/CP/M Phase 1)

Standalone Zilog Z80, first deliverable of the Microsoft SoftCard + CP/M
plan. **No Apple II dependency**: all bus traffic goes through the abstract
`pom2::Z80Bus` (memRead/memWrite/ioRead/ioWrite), so the core links alone
(the test targets compile `Z80.cpp` with zero other sources). `SoftCardZ80`
(next section) implements `Z80Bus` with the SoftCard's six-window
translation over `Memory` (MAME `src/devices/bus/a2bus/a2softcard.cpp`
dma_r/dma_w — NOT a plain +$1000 wrap).

Decoder = x/y/z/p/q field decomposition (z80.info/decoding.htm — the same
structure MAME's `z80.cpp` tables flatten): the LD and ALU matrices collapse
to two generic paths, everything else is a z-keyed switch per prefix page.
Full coverage: main/CB/ED/DD/FD/DDCB pages, undocumented IXH/IXL, DD CB
register write-back, SLL, ED NONI slots, IM 0/1/2, NMI, EI shadow
instruction, HALT, R refresh counting, documented T-state totals.
`step()` is the only execution entry point (returns consumed T-states);
budget pacing lives in the caller. Each DD/FD prefix retires as its own
4-T `step()` with interrupts deferred until the opcode
(`State::pendingPrefix`) — folding the chain into one step let a crashed
guest in a $DD/$FD sea hold the host lock unboundedly (2026-07-12 bug
hunt).

The three zexall-killer undocumented behaviours are modelled exactly, not
approximated:

- **X/Y flags** mirror bits 3/5 of whatever byte each instruction
  "publishes" — the result for most ops, the **operand** for `CP r`, an
  internal `A+value`/`A-value-H` sum for LDI/LDD/CPI/CPD.
- **MEMPTR/WZ**: `BIT n,(HL)` leaks WZ's high byte into X/Y, so WZ is
  maintained across every instruction that loads it (indexed EA, 16-bit
  loads, ADD/ADC/SBC 16, EX (SP), jumps/calls, I/O, block ops, interrupts).
- **SCF/CCF** X/Y use the "copy from A" NMOS rule (no Q-register model) —
  the behaviour zexall's silicon CRCs encode.

**Block-I/O repeat flags are a separate rule** (fixed 2026-07-30).
`INIR`/`OTIR`/`INDR`/`OTDR` do NOT leave the per-iteration INI/OUTI flags in
place: on every iteration that still has work to do (B ≠ 0 after the
decrement) the Z80 re-derives **X/Y from the rewound PC's high byte** (the
LDIR/CPIR rule), **H from B's low nibble** when carry is set, and **P/V from
the parity of B±1 (or B) xored against the incoming P/V** — plus `WZ = PC+1`.
MAME calls this `block_io_interrupted_flags()` (`z80.cpp:580-604`, invoked by
the inir/otir/indr/otdr macros in `z80.lst:769-880`) — **except the `WZ =
PC + 1` term**: [A] Visual Z80 (transistor-level die simulation, via
hoglet67/Z80Decoder#2) is the evidence for it, MAME added it in
`580447173e` (2023-12-03) and **lost it again** in `0c42667cf0` (2024-06-03);
POM2 keeps it (AMONT FAUX, audit `parite-queue-storage-bus-cpu`). POM2 used
the non-repeating formula for all eight opcodes.

**zexdoc/zexall are structurally blind to this**: they run under CP/M and never
execute an I/O block instruction, so both stayed 100 % green while all four
repeating opcodes were wrong ~99.5 % of the time. Note MAME's `pv_val` is a
LAZY field whose getter re-parities the stored byte, so the flag that actually
lands is the *inverse* of the `(pv_old ^ pv())` it stores — P/V ends up SET when
the two agree. Transcribing that expression literally gets it backwards.
Pinned by `z80_block_io_flags`.

**Tom Harte 65x02-style Z80 suite.** [SingleStepTests/z80](https://github.com/SingleStepTests/z80)
publishes the same per-opcode JSON as the 6502 corpus (1 000 vectors/opcode,
full architectural state + a T-state bus trace), and `Z80::State` exposes
everything it pins — including WZ, I, R, IM and IFF1/2 — so the mapping is
direct. A full local sweep of **1 092 opcode files / 1 092 000 vectors**
(base + CB + ED + DD + FD + DD CB + FD CB) checking A F B C D E H L, all four
shadow pairs, IX IY SP PC WZ, I R IM IFF1 IFF2, every listed RAM cell and the
T-state count gives **100 %**, with one documented exception:

- **`37`/`3f` (SCF/CCF) and their DD/FD forms** fail on **F bits 3+5 only**
  (~22 % of vectors). That is the **Q register** gap already listed as
  out-of-scope below: the undocumented X/Y result depends on whether the
  *previous* instruction wrote F. Masking those two bits takes the sweep to
  1 092 000/1 092 000. Everything else — including all of ED's block ops and
  I/O, which zexall cannot reach — is silicon-exact.

The corpus is ~1.4 GB and only publishes *defined* opcodes (undefined ED slots
404), so it is not vendored or gated; the harness used for the sweep lives in
this session's notes rather than in `tests/`, and the two rules it found are
pinned inline instead.

Pinned by four tests (all link `Z80.cpp` only):

- `z80_core` — committed smoke, no external data: spot assertions across
  every opcode page + T-state totals + IM1/IM2/NMI/EI-shadow. Fast gate.
- `z80_block_io_flags` — the INIR/OTIR/INDR/OTDR interrupted-iteration rule,
  16 Tom Harte vectors embedded inline (carry set/clear × data bit 7 set/clear
  × both H nibble edges). No download.
- `z80_zexdoc` / `z80_zexall` — Frank Cringle's exercisers (CRCs captured
  on real Zilog silicon; zexall adds the undocumented flags). Binaries are
  configure-time downloads, SHA-256 pinned (Klaus pattern), from
  anotherlin/z80emu. Each run retires ~46.7 G T-states (~50 s native,
  label `slow`). **Both pass 100 %** (67 + 67 blocks OK). zexdoc alone is
  NOT a sufficient gate: it masks X/Y, and the one bug it missed was
  exactly a BIT n,r X/Y rule (X/Y copy the full register, not the masked
  result) that only zexall's CRCs caught.

Out of (current) scope: intra-instruction bus-cycle timing (irrelevant
for the bus-master SoftCard design), the Q register (the only thing standing
between the Harte sweep above and a clean 100 % unmasked — **rule fully
characterised below** if it is ever worth doing), IM0 arbitrary-opcode
injection (only RST assumed — CP/M runs with interrupts off).

**The Q register rule, should SCF/CCF exactness ever be wanted.** Derived and
validated against `z80/v1` at **1000/1000 on each of the six affected files**
(`37`, `3f`, `dd 37`, `fd 37`, `dd 3f`, `fd 3f` — 6 000 vectors):

```
Q = F as left by the PREVIOUS instruction, if that instruction wrote F;
    0 otherwise.
SCF / CCF:  F bits 3+5  =  ((Q ^ F_before) | A) & 0x28
```

The DD/FD-prefixed forms are the same rule with **Q = 0**: each prefix retires
as its own instruction (`State::pendingPrefix`) and does not write F, so it
clears Q. `(F_before | A) & 0x28` is 1000/1000 on all four prefixed files.

Note MAME's own expression (`z80.lst:6427-6470`,
`m_f.yx_val = (m_f.yx_val & Q) | A`) does **not** transcribe literally — its
`Q` is a derived value, not a raw mask, and taken at face value it scores only
548/1000 on `37`. Same lazy-field trap as `pv_val` in the block-I/O fix.

Cost of adopting it: a `q` byte in `Z80::State` (snapshot version bump) is the
easy part; the invasive part is that **every** instruction path must then
maintain q — set it to F when it writes F, clear it otherwise, prefix
retirement included. That is a change to every opcode's epilogue for undocumented
flag bits no CP/M or Apple II software reads, which is why it stays out of scope.

### SoftCard Z80 (`SoftCardZ80.h/.cpp` — CP/M Phase 2)

Microsoft SoftCard, ported from MAME `src/devices/bus/a2bus/a2softcard.cpp`
(R. Belmont, 176 lines; line refs in the source). Catalog key `softcard`,
no ROM to probe (the hardware has none — the CP/M boot disk finds the card
by toggling slot windows). Three hardware facts drive the whole design:

- **The toggle is a `$CnXX` WRITE** (MAME `write_cnxx`, :88-109), not a
  DEVSEL access — reads of `$CnXX` float. Grant side releases the Z80's
  WAIT line and raises slot DMA; release side re-asserts WAIT, so the Z80
  **freezes in place and resumes exactly there** on the next grant. Only
  the *first* grant after a bus reset resets the Z80 to PC=$0000
  (`m_FirstZ80Boot`). The Z80 releases the bus itself by writing its own
  `$CnXX` through the $E000 window (6502 $Cn00 = Z80 $En00).
- **Six address windows** (dma_r/dma_w, :111-176), NOT a plain +$1000
  wrap: Z80 $0000-$AFFF→$1000-$BFFF, $B000-$BFFF→**$D000** (LC),
  $C000-$CFFF→$E000, $D000-$DFFF→$F000, $E000-$EFFF→**$C000 (I/O)**,
  $F000-$FFFF→$0000 (zero page). CP/M gets RAM at Z80 $0000 and its BIOS
  sits on the Language Card. All accesses go through
  `Memory::memRead/memWrite` — the real bus — so soft-switch side
  effects and LC/aux paging behave identically for both CPUs.
- **Z80 clock = 2× the 6502** (:41). `dmaRun` converts 2 T-states → 1
  6502 cycle (odd-T carry kept across slices) and feeds
  `Memory::advanceCycles` per Z80 instruction, so **emuCycles never
  leaves the 6502 domain** — video event log, Disk II LSS and audio
  pacing are CPU-agnostic.

**Arbitration** is a generic DMA daisy-chain hook, not SoftCard-specific
(mirrors MAME's a2bus DMA): `SlotPeripheral::dmaActive()/dmaRun()` +
`SlotBus::dmaClaimant()` (lowest slot wins), consumed by
`EmulationController::runCpuSlice` — the single point both `workerLoop`
and `tickFrame` now route their 4096-cycle chunks through. Hand-over is
instruction-precise in both directions: the granting `STA $CnXX` calls
`M6502::stop()` so the in-flight `run()` chunk ends at that instruction
boundary (`run` re-arms `running` on the next call), and `runCpuSlice`
gives the chunk remainder to the other CPU instead of burning dead time.
Single-step (`Mode::Step`) calls `stepBusMaster`: it advances one Z80
instruction while the SoftCard owns the bus, otherwise one 6502 instruction.
The debugger's disassembly, breakpoints and profiling remain 6502-centric;
stepping the Z80 does not add its execution to the 6502 history.

Snapshot: the full Z80 register file + enabled/firstBoot/T-carry go into
the card's `SLOTn` blob (magic `SFZ2`, hand-packed little-endian, foreign
blobs ignored). The rewind ring captures slots, so bus ownership
round-trips through rewind; **file snapshots don't** (`includeSlots=false`
by design) — `restoreMachineState` therefore force-disarms any live DMA
claimant before restoring, so loading a snapshot mid-CP/M can't leave a
stale Z80 executing over the restored RAM (2026-07-12 bug hunt). A file
snapshot *saved* mid-CP/M still won't resume the session (the parked-6502
continuation runs without the Z80's results) — inherent to slot-less
snapshots, same category as the excluded disk state. The Apple IRQ line
is **not** wired to the Z80 (matches MAME; CP/M polls).

Two behaviours that look like bugs and are hardware-faithful (2026-07-12
bug hunt, verified against UTAIIe 5-28 + MAME source): (1) on IIe-class
profiles a Z80 write through the $E000 window to $C007 (SETINTCXROM)
wedges the machine — INTCXROM masks $CnXX writes, so the Z80's own
release toggle can no longer reach the card until RESET. Real IIe MMU
inhibits I/O SELECT' the same way; MAME delivering write_cnxx under
INTCXROM is *its* view-banking simplification, not oracle behaviour.
(2) Any $CnXX write toggles the bus — including AI `/mem` pokes sweeping
the card's slot page (the endpoint is deliberately bus-faithful); an
agent that wedges the machine this way recovers via `/reset`.

Pinned by `softcard_toggle`: window math edges, write-toggles/read-doesn't,
first-boot vs resume semantics, Z80 executing from translated RAM +
zero-page window write, snapshot round-trip, and a full
`tickFrame` 6502→Z80→6502 frame through `runCpuSlice`.

**CP/M boot (Phase 3) — WORKS.** Two end-to-end gates (media-gated, skip
when absent, ROM-test pattern), both booting to a live `A>` in ~11 M
cycles:

- `softcard_cpm_boot` — II+ 40-col: `disks_5.4/dsk/cpm22.dsk` = the
  "Softcard 16-sector disk (Microsoft 1980)" 44K v2.20 master (Asimov
  `images/cpm/os/`).
- `softcard_cpm_boot_iie` — //e + IIe paging: `disks_5.4/dsk/cpm60k.dsk`
  = 60K v2.23. Cross-checked against [D] MAME `apple2ee -sl4 softcard`
  — banner byte-identical.

Sysgen gotchas the bring-up surfaced (they *look* like emulation bugs and
are not): the 56K/60K sysgens print through the **IIe 80-col firmware**,
which stores even display columns in AUX $0400 — a main-RAM-only screen
scrape sees every other char missing ("Sfcr PM"); and on a II+ those same
sysgens write $00s (wrong machine class — they need the IIe console, MAME
behaves identically). The 44K master is the correct II+ image. The boot
also exercises the LC heavily: 56K/60K CBIOS lives in the Z80's
$B000-$DFFF windows = 6502 $D000-$FFFF Language Card RAM.

**65C02 indexed-write dummy read** *(2026-10-31, mb-audit)*. The 65C02 kept
the double access of `STA/STZ/INC/DEC abs,X` and `STA abs,Y` when no page is
crossed: the extra cycle READS the target (`M6502::cmosIndexedWriteDummyRead`);
a page crossing re-reads PC+2, `STA (zp),Y` re-reads the pointer's high byte,
neither emitted. Settled on silicon — hoglet67/6502Decoder's bus captures of a
Rockwell R65C02 and a 65C12 (`test/beebr65c02`, `test/master`): ~2 900
`STA abs,X/Y` with a low AAL carry the target's old value in that cycle, and
on 564 `INC/DEC abs,X` the dummy byte equals the real read every time (the
capture's own consistency check). SingleStepTests' 65C02 vectors say PC+2:
they are generated from an emulator core. mb-audit T263_1 ("Willy Byte",
`STA $C444,X` clearing a Mockingboard T1 IRQ) pins it on an enhanced //e.

**NMOS indexed dummy read** *(2026-09-08, bug hunt #8)*. A 6502 adds the
index to the low byte first and performs a real bus READ at that un-fixed
address before correcting the high byte: on every `STA abs,X/Y`,
`STA (zp),Y` and RMW `abs,X`, and on a page-crossing `LDA abs,X/Y` /
`(zp),Y` (SingleStepTests/65x02 `6502/v1` bus traces) — so `STA $C030,X`
clicks the speaker twice on a ][ / ][+ / unenhanced //e. `M6502::
nmosIndexDummyRead` is the indexed twin of `rmwSecondBusCycle`; the 65C02
re-reads the last operand byte instead and emits nothing. No measurable cost
on `pom2_bench`. Pinned by `cpu_nmos_index_dummy_read` with the speaker
toggle counter as the bus witness; the full Tom Harte NMOS + CMOS corpus
still passes.

### SoftCard II (`SoftCardIICard`)

Microsoft's Z-80 SoftCard II, catalog key `softcard2`: a 6 MHz Z80 on 64 KB
of its own, the Applicard's design rather than the SoftCard's. It is **not a
bus master** — both CPUs run all the time and only meet at an AMD Am2950
bidirectional latch, so the card is paced by `advanceCycles` like the
Workstation Card, not by `dmaRun`. No MAME model; ported from izapple2's
`cardZ80Softcard2.go` (GPL-3.0) and checked against Microsoft's CP/M 2.28B
for the card, which boots to `A>` on a //e with the card in slot 4.

| 6502 (DEVSEL, A0-A1) | | Z80 (any port, A0) | |
|---|---|---|---|
| read `$C0n0` | byte from the Z80, empties it | `IN` even | byte from the 6502, empties it |
| read `$C0n1` | status: b7 Z80 byte waiting, b0 own byte not taken | `IN` odd | the same, mirrored |
| write `$C0n0` | byte for the Z80 | `OUT` even | byte for the 6502 |
| write `$C0n3` | resets the Z80 and the latches | | |

**Boot mode** (reset → first `OUT`): the card's RAM is empty, so every Z80
read below `$8000`, opcode fetches included, takes the 6502's latch, and a
write below `$8000` goes back to the 6502 only (A15 low is the mailbox —
sbabcoc's SoftCard2 HARDWARE-REFERENCE.md; izapple2 also stores it in RAM,
and no known code tells them apart). CP/M's 6502 loader
feeds the Z80 its first code that way. A read on an empty latch holds the
Z80 (its WAIT line on the card): the instruction is undone and re-run, with
the bytes it already took replayed (`fetched_`, in the snapshot), and a held
Z80 loses its time. The first `OUT` ends boot mode and is not delivered.
Pinned by `softcard2_card`; the boot half needs
`disks_5.4/dsk/softcard2_cpm228b.dsk` (in the test-media archive)
and also boots it on a ][+ whose console is a Videx Videoterm in slot 3.

**The 6502 BIOS calls in the trace** *(2026-10-31)*. Under CP/M the Z80
asks the 6502 for every sector, character and screen operation through the
mailbox — 17 commands, their names from Microsoft's manual, their byte
counts from sbabcoc's SoftCard2 HARDWARE-REFERENCE.md. `SoftCard2Protocol`
reads the byte stream (command, Z80 parameters, 6502 reply; READSEC adds
the sector only on status 0, WRITESLOT's character follows the reply) and
writes one line per call into the OS-call trace (`SC2  READSEC S6,D1 T17
sector 0 -> ok`), fed only while the trace's observer is on the Z80. The
boot's own transfers are 6502 -> Z80 only and an idle decoder ignores them.
`softcard2_card` also pins the loader's slot table at Z80 `$F3B9-$F3BF`
(CCS 7710 = 3, Super Serial = 6, Disk II = 2) and the BIOS extension words
at `$F38E-$F395` (`$0D54 $0D44 $1600 $DB00`, as sbabcoc measured).

### Z80 cards with their own RAM (Applicard, Premium SoftCard)

**PCPI Applicard** (`ApplicardCard`, catalog `applicard`) — the SoftCard
II's design with a 2 KB boot ROM: MAME `a2applicard.cpp`, with izapple2's
port decode (each Z80 port repeated over its 32-port range, as the OEM
manual says; MAME decodes the exact ports). ROM-gated on
`roms/applicard_v9.bin` (RetroBIOS `a2aplcrd.zip`). PCPI's CP/M 2.2 boots
from it; pinned by `applicard_card`.

**Premium SoftCard //e** (`PremiumSoftCard`) — Microsoft's AUXILIARY-slot
card: the extended 80-column card's 64 KB and 80 columns with a 6 MHz Z80B
on that same RAM. Not a slot card, so not in the catalog: setting
`premium_softcard` (Devices ▸ Z80 / CP/M cards), seated on SlotBus **slot 0**, which a //e
does not have — Memory decodes $C080-$C08F itself — so the card gets the
bus's pacing, reset, rewind (`SLOT0`) and CPU-clock fan-out — the last two
since the 2026-10-31 bug hunt, when they still walked slots 1-7 only. It
holds the one aux slot, so no RamWorks beside it: `Memory::setAuxSlotPort`
drops the geometry to one bank and `$C071/3/5/7` swap nothing (bug hunt
2026-11-01). No emulator had it and no
programmer's manual is online; everything below is read off Microsoft's CP/M
2.25 and 2.26 (6502 and Z80 BIOS) and the Installation manual pp. 72-74:

- The Z80's memory is the aux RAM by physical address
  (`Memory::auxPhysical`: $C000-$CFFF the aux LC bank 1, $D000 bank 2,
  $E000 the rest) — **except $0400-$07FF**: two AM9114 SRAMs on the board
  hold the text page the 6502 and the video see, and the Z80's own
  $0400-$07FF is DRAM under it (`dram0400_`). Sharing that page let every
  character on screen overwrite GBASIC's code (`6 * 7 = 6`).
- The Z80 calls the 6502 with `CALL $0040` → `LD I,$80`: the card sees I
  on A8-A15 in the refresh cycle and holds the Z80. The 6502 polls the
  status byte (RAMRD read of aux $2000 = the Z80's I; $FF is the console
  fast path), serves the 7-byte mailbox at $45-$4B, releases with $41.
- `$C07E` (`Memory::AuxSlotPort::c07eWrite`): bit 0 Z80 out of reset,
  bit 2 the 6502's aux accesses have A15 inverted, bit 6 run.
- Hot path: `auxDivert_` folds into `iieFastRead_`, `auxFlip_` into
  `iieWriteSlow_` (memWrite's //e gate, formerly `bankTrace_`) — a //e
  without the card runs the same instructions as before.
- Not forced by anything the software does: that the status answers only
  while bit 6 is set (the boot still works without that gate), and the
  6 MHz figure (the manual's "three times as fast"). RAM contention between
  the Z80, the 6502 and the video is not modelled.

Pinned by `premium_softcard`: both CP/M versions boot, `DIR`, GBASIC
computes `6 * 7`; negative controls for the text-page SRAM.

### ALS "The CP/M Card" (`AlsCpmCard`)

Catalog key `alscpm`; moved here from the backlog entry
[CARDS-011](docs/backlog/cards.md#cards-011) on 2026-11-13.

**Asked for by:** a letter about a Z80 card run in "ALS CP/M Card" mode with
an SSC-compatible serial card. No emulator had this card (MAME's
`a2bus/cards.cpp`: `softcard`, `applicard`; AppleWin: `CT_Z80` = SoftCard),
and its register map is in no manual: it was read off ALS's software.
`als_boot_probe` (probes target) boots a disk against a logging stub card.

**Sources (opened, not in the tree except Disk 1).** The User's Guide is
grade **[B]**; every register fact below was read off ALS's own software,
grade **[C]** — the contract the card must meet, not a measurement of it:
- *The CP/M CARD User's Guide*, ALS 1982 —
  <https://www.callapple.org/wp-content/uploads/2024/07/ALS-CPM-Card.pdf>
  (§ 5: 6 MHz Z80B, 2 MHz while it touches the Apple; "an additional
  64K"; banks by an OUT of 0/1; a write to the slot toggles the Z80; an
  on-card clock interrupting with RST 30).
- CP/M 3.01C, VintageWare via Asimov `images/cpm/os/` — the 5.25" disks
  and the ProDOS `/BOOT` (`CPM3.SYSTEM`, `ZBOOT`, `CPMLDR`, `RWTS`, `APPLE`).

**How the card works, and where each fact comes from:**
- **Detection.** CPM3.SYSTEM ($237D) / Disk 1 boot ($0900) clear $08FE,
  copy an 8-byte SoftCard stub to Apple $1000 and `STA $Cn00` for n = 7…1.
  A SoftCard runs the stub at Z80 $0000, which toggles straight back. The
  ALS starts at Z80 $0000 = Apple **$9000**, where ZBOOT is loaded
  (CPM3.SYSTEM's load table: rwts $8800, apple $0300, zboot $9000, cpmldr
  $9100); ZBOOT finds no RAM at Z80 $5000, stores $FF to Z80 $78FE (Apple
  $08FE) and its toggle address $6n00 at $73C9.
- **Bank 0 = the Apple, SoftCard map with Z80 A15 inverted**, below $E000;
  Apple $7000-$8FFF unreachable. Every address above fits it: ZBOOT/CPMLDR
  at $0000/$0100, the call page at $7300 (Apple $0300), Apple $C000 at
  $6000, CPM3.SYS's banked BDOS/BIOS at $2B00-$5FFF = Apple $BB00-$BFFF and
  the language card.
- **Bank 1 = card RAM $0000-$DFFF; $E000-$FFFF common** (resident BDOS/BIOS
  at $F200). 56 + 8 KB = the card's 64 KB.
- **Bank select** = BIOS SELMEM $F944: `OUT ($00)` of $F0 (bank 0) or $FF
  (bank 1). Data bit 0; the port is not decoded in the model.
- **6502 ↔ Z80 calls** go through Apple page 3 (the `apple` file): the
  6502 loops at $035C saving A/X/Y/P/S in $45-$49, `STA $Cn00`, then
  `JSR ($03C7)`; the Z80 side ($7312/$7335) stores the target and toggles
  through $6n00. $7388/$7392 read and write any Apple byte via the 6502.
- **Clock.** 60 Hz: the BIOS handler at $FB94 counts $3C ticks to a second;
  vectors at $0030 and $0038 of bank 1; interrupts only enabled in bank 1;
  no port read to acknowledge.
- **Console.** The ALS BIOS keeps an IOBYTE: each character entry copies
  $0003 from the TPA bank and dispatches on the field (banked BIOS $5B6F):
  slot per value at Apple $08F5-$08F8, driver per card type. CONST follows
  CON:, AUXIST follows RDR:.

**Also pinned** (`als_cpm_card`): the speed — 6 MHz on card RAM, and an
Apple access waits for the next bus-cycle edge then takes the whole cycle
(NOPs fetched from Apple memory run at one per 2 bus cycles); and 3.01C's
ProDOS path — booted from ProDOS on a slot-5 hard disk
(`disks_3.5/als_cpm3_prodos_800k.po`, A: = /CPM/SYSTEM through MLI calls),
INITRAM builds the RAM disk in ProDOS's /RAM and it answers as D:. Two
media findings on the way: Disks 2 and 3 end their directory in a sector
the formatter never wrote (zeros, now read as free entries); and the 800K
volume's virtual disk has DIR/PIP/INITRAM… entries written by an archiving
tool with 8-bit block numbers on a 16-bit format — they load as garbage on
the real card too, so the test takes INITRAM from the 3.01C ProDOS disk
(`disks_5.4/dsk/als_cpm3_prodos_disk_301c.cpm`, CP/M sector order, now
read by `pom2_cpm`) and PIP from Disk 1.

**Left:** [F] the RTC's rate on a PAL machine is assumed 60 Hz (a crystal on
the card; nothing in the software says otherwise). Settled by: the crystal's
marking on a real card, or a PAL machine timing CP/M's clock.

### E-Z Color Graphics Interface (`EzColorCard`)

An NMOS `STA $C0n0,X` reaches the card twice, read then write. With the access
window on, the write merges into the access the read scheduled: the byte lands
at the unmoved pointer and counts as a drop. With the window off it lands one
further. [D] openMSX's model; [F] no capture of the real chip (pinned
`ezcolor_card`).

Catalog `ezcolor`, any slot, no ROM. Steve Ciarcia's card from BYTE, August
1982: a TMS9918A with 16 KB of VRAM on a 10.738635 MHz crystal and its own
video output. [B] Its Fig. 4 (p. 65) decodes /DS, R/W and **A0 only**, so
every even `$C0nX` is the data port and every odd one the register port —
[D] MAME `a2bus/ezcgi.cpp:234-260` @ mame0287 reads `$FF` above `$C0n1`, and
POM2 did too until 2026-11-16. The VDP's /INT goes where **jumper JP2**
takes it (`EzColorCard::setInterruptWiring`, setting `ezcolor_interrupt`,
Card Monitor ▸ "E-Z Color /INT (JP2)", SDK `setEzColorInterrupt`): the
schematic wires it to pin 29, **/NMI**, and that is the default (since
2026-11-16, at pom2games' request); `irq` is the card rewired to pin 30 (MAME's
wiring, POM2's default before), and `open` the card built without JP2. An
NMI arrives at `$03FB` with nothing saved, where the ][ / ][+ Monitor's IRQ
path stores A at `$45` first ([C] `$FA40`) and the enhanced //e's pushes it
([C] `$C3FA` → `$C400`): a handler shared by both vectors opens `$03FB` with
`STA $45`. The NMI rides the bus's `/NMI` line: a wire-OR of the
slots (`SlotPeripheral::assertNmi`) that calls `M6502::setNMI` on its
falling edge only, so a card holding it low gets one NMI, and a snapshot
restores the level with no edge (`restoreNmiLevel`). A bus
reset (jumper JP1) pulls the VDP's /RESET (`TMS9918::resetPin`): it keeps
VRAM, and of the registers clears **R0 and R1 only** — [B] TI Data Manual
§ 2.1.7, «clears VDP registers 0 and 1» — so the table bases and the
backdrop survive; [D] MAME's `tms9928a.cpp` `device_reset` clears all eight
and POM2 followed it until 2026-11-28. Only a power cycle (`onPowerCycle`,
the cold boot) gives VRAM its power-on pattern and clears every register
(R7 = $0F, the white backdrop). Two table rules since 2026-11-28
(`ezcolor_card` § 6): in Graphics II on a TMS9918A / 9929A the colour mask
R3 b0-b4 also masks the pattern table (`TMS9918::gfxIIPatternMask`; [D] MAME
and openMSX, the latter citing a capture of the chip), and the undocumented
M3 + M1 / M3 + M2 modes keep Graphics II's per-third pattern table
(`hybridLineR4`; [D] meisei, openMSX, MAME agree). The VDP is **POM1's** (`TMS9918.h/.cpp`, the same author's
Apple-1 emulator, P-LAB Graphic Card), imported as-is so the two stay
syncable: namespace `pom2::tms`, no `pom1::Peripheral` base, byte-vector
state (`appendState` / `loadState` = POM1's serialize / deserialize field
for field), the VDP's own frame defined in the header — 262 lines of 342
clocks on its 10.738635 MHz crystal, 17067 nominal CPU cycles, 59.92 Hz (until
2026-11-16 the 59.94 Hz broadcast field, 17062, which the VDP does not draw;
POM1 `989d019b`). Writes call `renderBeamCatchUp` and a status read
`syncSpriteScanToBeam` with the CPU's in-flight cycles (POM1's Étapes 0/1),
so mid-line register writes split the raster where the beam is. Those
17067 cycles are nominal-NTSC ones: the card converts the Apple's CPU cycles
through a `SlotBusClock` (`setCpuClock`), so a TransWarp, a Zip or a PAL
machine leaves the VDP on its 59.92 Hz frame and its access-window timing
(ratio 1, every cycle as is, on a stock NTSC machine and in the SDK).

The card's monitor is its own: the 288 × 216 picture is a `CardVideoSource`
whose `ownsScreen` is always false — Display ▸ Card Monitor shows it next to
the Apple's (two monitors, as the card was used), or the main screen with
the switch at "Card video". With another picture card plugged (a
Videoterm, an UltraTerm, a VidHD), that card gets the Apple II Screen and the
E-Z Color the Card Monitor, whatever the slot order
(`pom2::preferScreenSource` / `preferPanelSource`, `CardVideoSource.h`,
pinned by `card_video_source`). Pinned by `ezcolor_card` (ports, read-ahead, a
Graphics I screen and its R7 border, the frame IRQ, reset, snapshot) and
`card_snapshot_contract`.

### DAN ][ Controller (`Dan2Card`)

ThorstenBr's [Apple2Card](https://github.com/ThorstenBr/Apple2Card): an 8255
PPI at `$C0n0-$C0n3` (mirrored over `$C0n4-$C0nF`) and an ATmega328P that
serves two SD cards as ProDOS block devices. Catalog `dan2`; any slot.

- **The 8255.** Port A (`$C0n0`) is the data byte both ways. Port C (`$C0n2`):
  bit 7 = /OBF, always high here (the ATmega takes a byte the moment it is
  written), bit 5 = IBF, high while a reply byte waits. The control register
  (`$C0n3`) takes the mode word `$FA` (ignored) and the *bit set/reset* form
  (bit 7 = 0), whose bit 0 is the EPROM's A8 — the slot page shown. Reset
  clears it.
- **The ATmega (HLE, izapple2 `dan2.go`).** `$AC`, then command, unit ($42/$43
  in ProDOS's order), buffer (ignored), block. Unit bit 7 picks SD slot B. 0
  STATUS / 3 FORMAT answer one code; 1 READ / 10 SAFEREAD a code + 512 bytes;
  2 WRITE a code, then takes 512 bytes; 4-9 the volume commands (one image per
  slot, volume 1); 11 the version (3.4.2). `$FF` (the EPROM's sync probe) and
  everything else: `$27`. No medium → `$28`, protected → `$2B`.
- **The page.** `roms/dan2_eprom.bin` (512 bytes, the project's own, zlib) is
  the reference and is what Slot Config loads; without it, or with setting
  `dan2_firmware` = `pom2` (Abstraction Levels toggle), POM2's page:
  `E0 20 A0 00 E0 03 A2 3C`, a SAFEREAD of block 0 to `$0800` → `JMP $0801`
  with X = `$n0` or on to `SLOOP`, the driver at `$CnFF` (`$CnFE` = `$B7`,
  as the EPROM). No boot menu.
- **Media.** The card holds a never-plugged `ProDOSHardDiskCard` for its two
  backings and forwards the bays to it, so the generic `media_slotN_bayM` keys,
  the Drive Rack and the block autosave all apply.
- Pinned by `dan2_card` (protocol, snapshot, and ProDOS 2.4.3 on a //e through
  both pages with the same driver results).

### CCS 7710 (`Ccs7710Card`)

Catalog `ccs7710`, any slot. California Computer Systems' Model 7710: a
Motorola 6850 ACIA decoded on A0 alone across $C0n0-$C0nF (MAME
`ccs7710.cpp`), so even = control/status and odd = data — the $C0nE/$C0nF
the SoftCard II CP/M BIOS uses. Status per the MC6850 sheet: RDRF, TDRE
(always set outside master reset — the line is infinitely fast — and clear
in it, as the sheet's "clears the status register" and MAME's `6850acia`
`status_r` have it), /DCD and /CTS low, OVRN, IRQ
from CR7 (receive) and CR6:5 = 01 (transmit); CR1:0 = 11 is master reset,
the power-up state. What it sends goes to a spool the ImageWriter takes
(`PrinterCoordinator::SourceKind::Serial6850`); `receive()` queues bytes
from the host.

**Firmware: LLE reference and POM2's page.** CCS's two 256×4 PROMs
(`7710-03h.u5`/`l.u6`, MAME `ROM_NIBBLE`: each holds one nibble of every
byte) load from `roms/ccs7710_03h.u5` + `roms/ccs7710_03l.u6` and execute —
the reference (Abstraction Levels: `ccs7710`, L2). RetroBIOS has no
`ccs7710` set; they are catalogued from POM2's own ROM archive
("CCS 7710-03 (POM2 archive only)", `RomMissingEffect::Degraded`), and a
tree without them, or `ccs7710_firmware` = "pom2" (the
panel's switch, a restart), serves POM2's own page (`ccs7710_pom2`, H1),
written from the 7710-03's disassembly (its comment block is the
behavioural spec): the serial-card ID kept byte for byte (`BIT $FF58 / BVS
/ CLC / BCS / [SEC] / CLV` — `$Cn05` is the output entry, the `$38` at
`$Cn07` is a SEC and the input entry); the first call master-resets the
6850 (`$A3`), keeps its mode `$51` in `$07F8+n`, the case mask `$20` in
`$06F8+n`, and moves CSW to `$Cn05` or KSW to `$Cn07`; output sends the
byte as it is (8 bits) and echoes it through COUT1 unless `$06F8` bit 7;
input shows the character under the cursor flashing and steps RNDL while
it waits, drops typed keys except Ctrl-A, raises RTS on a byte, sets bit 7,
restarts on Ctrl-R, drops line feeds; Ctrl-T from the line or Ctrl-A + a
key is a command — Ctrl-X ends terminal mode and calls SETKBD, Ctrl-S sends
a break (control `$70`), Ctrl-F / Ctrl-H full / half duplex, anything else
terminal mode, where received text is displayed (lower case through the
mask) and typed keys go out. The PROM's quirk is kept too: `$06F8` is
shifted right on every entry and back only after an output call. Its own
code, so its loop timing — and the number of RNDL steps while input waits —
is not the PROM's. The first version stripped bit 7, never echoed, never
set the 6850 up and had no terminal mode; the comparison found each.

`ccs7710_card` runs the same ][+ sessions on both pages — PR#1 / PRINT /
PR#0 then IN#1 taking Applesoft lines off the line; and a terminal session
(cursor, Ctrl-R, Ctrl-T, typed keys, Ctrl-A Ctrl-F / S / H / X, keyboard
back) — and requires the same bytes sent, screens and 6850 control at
every checkpoint (negative controls: echo off, case mask off). `softcard2_card` pins the CP/M side (type 3 in the slot scan; ^P
sends DIR to the 6850).

### Saturn 128K (`SaturnCard`)

Catalog `saturn`, any slot. MAME `ramcard128k.cpp` decode — $C0n0-3 /
$C0n8-B language-card switches, $C0n4-7 / $C0nC-F block 0-7 — with a
two-access write-enable where, unlike Apple's card, a write counts as an
access (Saturn Operations Manual pp. 70-72; MAME's card enables on the
first access, POM2 had copied Apple's reads-only rule until 2026-10-31). The card
takes $D000-$FFFF over the bus INH line (`Memory::LcInhibitor`, MAME
`a2bus_inh_w`): reads while it reads RAM, and EVERY write while it holds
either side. Under INH_READ with its writes off, it drops the write, and the
motherboard language card never sees it (MAME `apple2.cpp:236-281`,
`apple2e.cpp:826-870`; bug hunt 2026-11-01). Its read side folds into
`romFastRead_`, and writes above $D000 were already slow. Pinned by
`saturn_card` on the real bus, with a negative control on the fold, and by
Saturn's own `RAMTEST128K` (the 1982 software disk,
`disks_5.4/dsk/saturn128k_software.dsk`, from the Apple II Documentation
Project): every mode check, the static and the dynamic test of all sixteen
4K banks pass. With Apple's reads-only rule it answers `?NOT RAM` at once.

### Videx UltraTerm (`VidexUltratermCard`)

Catalog `ultraterm`. MAME `a2ultraterm.cpp` on the Videoterm's
`Hd6845Crtc`: 4 KB VRAM in 512-byte blocks (Videoterm mode, A2-A3) or
256-byte pages (MCP bits 0-4), 4 KB firmware ($CnXX the slot's copy,
$C800-$CBFF, $CC00 firmware or VRAM by MCP bit 7), attributes from control
2. Its own video switch (MCP bit 6) is `ownsScreen`; the picture is R1 × 9
by R6 × (R9 + 1). ROM-gated (RetroBIOS `a2ulttrm`, `a2ultrme` — the
enhanced-//e set is preferred on a //e). Where izapple2 differs (ninth dot,
cursor, lowlight level) the header says which was kept. Pinned by
`videx_ultraterm` — the real firmware's PR#3 in slot 3 of a ][+.

## Memory

**The paste hand-over happens on the `$C000` read** *(2026-09-08, bug hunt
#6)*, never inside the `$C010` access: re-arming the strobe there makes the
//e's "wait for the key to come back up" idiom (`BIT $C010` / `LDA $C010
: BMI -`) consume one queued byte per poll. `Keyboard::readLatch()` promotes
on the `$C000-$C00F` read, lock-free unless the strobe is clear AND a byte is
waiting (`pasteArmed_`, the second half of the mirror).
`Memory::accessCycle()` is `cycleCounter` plus the in-flight instruction's
elapsed cycles — the stamp `pushVideoEventLocked` uses — for a card that
keeps its own cycle-stamped log of the same accesses (the Chat Mauve latch
ring). Pinned in `paste_smoke`.

### What lives outside Memory now

`Memory` is still the bus, the paging and the RAM, but concerns that used
to swell it were split out (one concern per file) — the three below, and
`MemoryVideoLog`, `MemoryPaste`, `MemoryLanguageCard`, `MemoryGamePort`,
`MemorySnapshot*`, `MemoryCpuView` and `MemoryProfile_IIcClass`:

- **`Keyboard.h/.cpp`** — the keyboard latch and the host paste FIFO. The
  `$C000` read is `keyboard_.readLatch()` — lock-free over `latchMirror()`
(an atomic republished under Keyboard's own mutex) unless a paste byte is
waiting; the cold IIe status reads
  ($C011/$C012/$C019) use `keyboard_.lastKey7()`. `Memory::pasteText`
forwards with `foldToUpper = !iieMode`, and `Memory::queueKey` folds a live
a-z to A-Z the same way on a ][ / ][+ (bug hunt 2026-09-29).
- **`PaddleInputs.h`** — the game port: paddles, buttons, Open/Solid-Apple +
  Shift, and the $C070 RC-discharge latch. The $C061-$C067 read path calls
  `paddles_.button0/1/2()` and `paddles_.discharging(idx, cycleCounter)`;
  the snapshot serialises `paddles_.latchCycle()`.
- **`MemoryWatch.cpp`** — the debugger's write/read watchpoint bookkeeping
  (the hot-path halves stay in Memory; see § Debugger).

Pinned behaviour-preserving by `input_io_smoke`, `paste_smoke` and
`ui_worker_contention` (2026-08-23).

### `loadAppleIIRom` dump shapes

- **16 KB**: `$C000-$FFFF` direct (MAME/AppleWin).
- **20 KB** II+ system pack: 4 KB filler skipped (loader). Pinned
  `system_profile_smoke::test20kIIPlusRomLoad`.
- **32 KB** //e "system+video": firmware at offsets `0x4000-0x7FFF`;
  lower half = video/charset (`loadCharRom`). `pickLower16KFor32K=false`.
- **32 KB** //c/+ dumps: TWO 16 KB banks side-by-side (bank 0 lower
  = cold-reset entry; bank 1 upper = alt firmware via `$C028`
  ROMBANK). `pickLower16KFor32K=true`; upper stashed into
  `IIcClassProfile::altFirmware_`. Both halves carry valid-looking reset vectors —
  profile is source of truth.

### //c-class detection (MAME `apple2e.cpp:1275-1299` content probe)

- `payload[0x3BC0]==0x00` → //c-class (`Memory::iicProfile_` set;
  forces INTCXROM on every reset; //c has no physical slots). Fires
  for both 16 KB rev-255 AND 32 KB rev-0/3/4/X //c+ dumps.
- `payload[0x3BBF]==0x05` (after //c match) → //c+
  (`IIcClassProfile::isPlus_`; gates on-board IWM + MIG). Plain //c uses `A2BUS_DISKIING` at
  slot 6 (MAME `apple2c()` `apple2e.cpp:5168-5188`).
- `IIcClassProfile::hasAltBank_` is narrower: true only on 32 KB dumps
  providing an alt-firmware bank. 16 KB rev-255 //c has `isIIcClass=true`
  but `hasAltBank_=false`.

### MemoryProfile (//c-class strategy)

All //c/+ memory quirks behind `MemoryProfile`
(`MemoryProfile.h` + `MemoryProfile_IIcClass.{h,cpp}`).
`Memory::iicProfile_` is **null on II/II+/IIe** → one `if
(iicProfile_)` branch on the hot path, zero virtual calls. Profile
owns: alt firmware (16 KB), ROMBANK flag, //c+ flag, 2 KB MIG
gate-array (`migRead`/`migWrite`, ported from [D] MAME
`apple2e.cpp:593-699` @ `mame0287` — **except** the drive selects:
[C] //c+ ROM `$E603`/`$E503`/`$E4F2` writes `$CE40` to select the 3.5" and
`$CE60` the 5.25", the reverse of MAME's `mig_w`, which kept the firmware
from finding any Sony on the rear port; POM2 follows the ROM), IWM/SmartPort hub pointers. Dispatcher
delegates: `forcesIntCxRom`, `romBankToggle($C028)`,
`onResetSoftSwitches`, `ioReadIWM/ioWriteIWM ($C0E0-$C0EF)`,
`internalRomRead/Write` ($C100-$CFFF under INTCXROM, incl. //c+ MIG
`$CC00/$CE00` + alt-firmware bank 1), `languageCardRomRead`
($D000-$FFFF alt firmware). `Memory::setIWM/setSmartPortHub/
setIWMAuthoritative` are façades. What stays in Memory: `ioudis`
(shared with //e), `intC8Rom`, LC/paging/generic soft switches.
Pinned: `iic_boot_trace_smoke`, `iic_nodisk_boot_trace_smoke`,
`system_profile_smoke`, `iwm_device_smoke` (`iicplus_boot_trace` is a
probe, built by `make probes`).

### IIe paging

`setIIEMode(true)` MUST be called BEFORE `loadAppleIIRom` (loader
split depends on the flag). Adds aux 64 KB, 4 KB `internalIORom`
for `$C100-$CFFF`, aux LC bank trio. `$C000-$C00F` switches update
`iieMemMode` bitmask; per-range routing (ALTZP `$00-$01FF`,
RAMRD/WRT `$02-$BFFF`, 80STORE+PAGE2 swap on `$04-$07FF` +
`$2000-$3FFF` when HIRES). All IIe paths gated behind `iieMode`.
Pinned: `iie_memory_smoke`.

### RamWorks III

Verbatim port of MAME `bus/a2bus/a2eramworks3.cpp`. Tiers 1/4/8/16/
48/128 (8 MB cap). Bus (MAME `:108-115`): writes to
`$C0n1/3/5/7` (predicate `(low & 0x09) == 0x01` over
`$C070-$C07F`) latch `bank = data & 0x7F`. Same accesses still
pulse paddle one-shot mirror.

**A bank number that is not installed selects nothing** *(2026-11-18)*: it
reads `$FF`, and what is written under it is dropped at the next select —
not an alias of an installed bank (the modulo POM2 used, on an uncited
claim) and not the previous bank (AppleWin). [B] the RamWorks III User's
Manual v1.4.1: each bank number belongs to one block of chips (Table 6-1),
"the bank numbers are not necessarily linear", and AE's own FindBanks
(p. 47: N / ~N at `$00/$01`, written from `$7F` down, read going up) is the
contract — pinned in both write orders by `ramworks_smoke`. The installed
banks carry Table 6-1's numbers (`Memory::ramWorksSlotForBank`):
`$00..count-1` for 256K / 512K / 1 MB, and for the 3 MB tier — the 1 MB
board with a 2 Meg expander — `$00-$17, $30-$37, $50-$57, $70-$77`, the
manual's "48 valid banks" (`$00-$2F` until 2026-11-18; a snapshot of a 3 MB
machine taken before that still loads, its upper 24 banks now answering to
the card's numbers). The 8 MB tier is no AE configuration: all 128 numbers,
as MAME [D]. `ramWorksBank()` and the debugger's `aux<n>` stay the backing
index; `ramWorksBankNumber()` gives the `$C073` value. [F] what an absent
bank reads on the iron. The snapshot's bank byte carries the absent state in
bit 7.

Storage = `ramWorksBacking_`, one 80 KB slot per bank
(`kRamWorksBankStride = 0x10000 + 0x1000 + 0x1000 + 0x2000`).
The aux* arrays hold the bank the CPU selected; the scanner always sees
bank 0 through `videoAuxData()`, which `Apple2Display` re-reads every
`render()` (bug hunt 2026-09-29). `ramWorksSwapToBank` memcpys
visible→backing[prev] then backing[curr]→visible.

Bank clamp `(data & 0x7F) % ramWorksBanks_` (MAME doesn't clamp,
allocates 8 MB always). IIe-only: `setIIEMode(false)` releases
backing. Wired in `applyProfile` between `setIIEMode(true)` and
`loadAppleIIRom`. Pinned: `ramworks_smoke`.

### Soft switches

Read OR write triggers. `$C030-$C03F` (speaker), `$C050-$C057`
(display modes) and `$C040` (game-port STRB) all do their side effect
on a READ **and** return `floatingBus()` — every undriven `$C0xx`
read must hand back the video-scanner byte, like real hardware (MAME
`apple2.cpp do_io`). A hard 0 here hangs vapor-lock poll loops: DROL's
cut-scene spins on `LDA $C050 / CMP #$80` (three consecutive scanner
reads via a display soft switch) and never unlocked while `$C050-$C057`
returned 0 — the same hang LinApple had, fixed in AppleWin 1.13.0 with
the floating bus, fixed here 2026-06-10 (pinned `vapor_lock` §(d)).
`$C061-$C067` are paddles + buttons on II/II+ — NOT cassette aliases
(only `$C020`/`$C060` are).

**The scanner address is now checked against the PRINTED map, not just
against MAME** *(2026-11-01)*. `Memory::floatingBus` is a verbatim port of
MAME's `apple2video.cpp` `scanner_address`, and that was the whole of its
provenance: a port of a port, pinned only for its PAGE2 / 80STORE gating.
Jim Sather, *Understanding the Apple II* (Quality Software, 1983) prints the
answer twice — **Figure 5.6, p. 5-11** (TEXT/LORES: the HBL base and display
base of all 32 character rows, pages 1 and 2, hex and decimal) and **Figure
5.9, p. 5-45** (HIRES, per scanline). POM2 reproduces **every value in both**,
plus the five rules p. 5-11 states above its table:

1. HBL is A12 in TEXT/LORES, so HBL and HBL' memory are disjoint — *"this is
   not true in HIRES mode"*, and Figure 5.9 shows the overlap (HBL base
   `$2068` against display base `$2000`, inside the same page).
2. HBL scanned memory begins **`$18` bytes before** display scanned memory
   **plus `$1000`**, with a 128-byte-segment wraparound.
3. *"The first address of HBL is always addressed twice consecutively,
   because H0-H5 is in the all zero state for two consecutive scans"* —
   MAME's `h_clock - (h_clock > 0)`, and the long cycle's second LD194 pulse.
4. In VBL, V3 and V4 are both true and the horizontal offset sum becomes
   H5-H4-H3 **minus 0100** (against H4-H3-H2 **minus 0011** at the top of the
   screen): *"$400 minus $8 gives $478; not $3F8."*
5. Horizontal scanning wraps at the 128-byte boundary: the address before
   `$400` is `$47F` in VBL and **`$147F`** outside it.

Plus the figure's footnote — 32 rows per frame, each scanned 8 consecutive
times except the last, scanned **14** (24x8 + 7x8 + 14 = 262). Pinned
`video_scanner_sather`, which probes the bus by walking a marker through RAM
rather than reimplementing the formula.

**An erratum in Sather, recorded so nobody "corrects" POM2 toward it.** Rule
2's printed Applesoft sequence ends `30 HBL = HBL+1024`. It must be **+4096**:
the prose one line above says "plus `$1000`", and the table settles it — row 0
has BASE `$400` and HBL `$1468`, and `$400 - 24` wrapped to `$468` plus 1024
would be `$868` (text page 2), which is not what is printed. POM2 and MAME set
A12 and are right.

**And the //e is different, which Sather also settles — twice over.** POM2
suppresses the HBL A12 bit on a //e (`if (!iieMode && h_clock < 25)`), MAME's
word alone until *Understanding the Apple IIe* (1985) was fetched on
2026-11-01. Its § TEXT/LORES Scanning, **p. 5-10**: *"In TEXT/LORES, A15, A14,
A13, and A12 equivalents are false (low, ground, zip). The A10 equivalent is
(80STORE' . PAGE2)', and the A11 equivalent is 80STORE' . PAGE2."* No A12
term — and that A10/A11 pair is exactly POM2's `Page2 = page2 && !80store`
base select, which the table at the foot of the same page spells out
(`PAGE 1` → `$0400-$07FF`, `PAGE 2, 80STORE` → `$0400-$07FF`,
`PAGE 2, 80STORE'` → `$0800-$0BFF`).

**The two editions differ exactly as the hardware does**, which is the second
confirmation and the better one. The 1983 book's rule 1 reads *"HBL scanned
memory begins `$18` bytes before display scanned memory **plus `$1000`**"* and
its Applesoft sequence has three steps; the 1985 //e book's reads *"HBL
scanned memory begins `$18` bytes before display scanned memory"* and its
sequence has **two** — `30 HBL = HBL+1024` is simply gone, because on a //e
there is no A12 image to add. Asserted by `video_scanner_sather`.

**And the silicon agrees** *(2026-11-08)*. `floating_bus_measured` matches
POM2's floating bus against 250 bytes READ OFF a real PAL //e rev B: a
program that fills HGR and text page 1 with their own addresses and samples
`$C070` on every cycle of three windows ([A] S. Champailler, Accurapple
`composite/video_scanner/vidscan.s` @ 69f45f3; only the numbers are used).
They cover the end of an HGR line into the next line's doubled HBL address,
the absence of A12 on a //e, a MIXED text row after line 159, and the VBL
after line 191 scanning HIRES addresses again. One recorded byte differs from
RAM (`26` for `25`), unexplained, so it is a wildcard. Run as a ][+ the
MIXED windows fail, which is the test's negative control.

**A //e RESET clears the DHGR (AN3) latch, and POM2 kept it** *(fixed
2026-11-01)*. `resetSoftSwitches(warm)` preserved `display.dhgr`, citing MAME
`apple2e.cpp:1459-1471` and Sather Fig. 7.1 — **both of which say the
opposite**. Sather, **p. 7-3**, note 1 to Figure 7.1 (read off a render of the
page, because this book's OCR is noisy): *"All soft switches except
KEYSTROBE, TEXT, and MIXED are reset when the RESET' line drops low. All soft
switches appear to be cleared at power up."* Three names, and AN3 — one of
the IOU's four annunciator soft switches, which is what drives DHGR on a //e
— is not among them. MAME agrees with its own citation and clears `m_an3`.
So Ctrl-Reset out of a double-hi-res program used to leave POM2 in DHGR where
the hardware drops to plain HGR, shredding the first frame after the reset.
Sather's own hedge is worth keeping in view: Figure 7.1 is *"only a functional
representation resulting primarily from my investigations"* — a very good one
that agrees with MAME, not a die shot.

**The vapor lock POM2 models is on that same //e page, in Sather's own code.**
*"If you zero out all scanned memory except for the bytes in the blanking
period preceding a given horizontal display line, you can detect the beginning
of that horizontal scan with the following loop"* —

```
PAGE1  EQU  $C054
WAIT   LDA  PAGE1
       BPL  WAIT
```

— which is the shape `vapor_lock` and DROL's `LDA $C050 / CMP #$80` both take,
and the reason an undriven `$C0xx` read must return the scanner byte.

**Open-Apple/Solid-Apple** OR'd into $C061/$C062 bit 7 alongside
joystick buttons (MAME `apple2e.cpp:2157-2169`); wired to host
Left/Right Alt (`Memory::setOpenAppleKey/setSolidAppleKey`, two sources
OR'd in `AppleKeyLatch.h`, gated by `keyboard_alt_apple_keys`); GLFW
key callback routes those even when ImGui has focus.

**IOUDIS** (`$C07E` SET / `$C07F` CLR; on //c the whole
`$C078-$C07F` range decodes SET/CLR by parity — every even address
sets, every odd clears). Init `true` on every reset — a deliberate
divergence: [D] MAME sets it only in `machine_reset`
(`apple2e.cpp:1215` @ `mame0287`), not in `reset_w` (Ctrl-Reset). [F]
Unverified: settled by the IIc Technical Reference or a //c read of
`$C07E` after Ctrl-Reset (`resetSoftSwitches`, audit
`docs/audits/parite-apple2e-2026-11-01.md`). Writes effective only on //c-class
(`Memory::iicProfile_` non-null; MAME `:2569-2587` gates `m_isiic`).

**RDIOUDIS is //c-class only, and it carries the floating bus** *(corrected
2026-09-07)*. The read lives in MAME's `c000_iic_r` (`apple2e.cpp:2336-2338`,
cases `$78/$7A/$7C/$7E`) and returns `(ioudis ? 0x80 : 0) | uFloatingBus7`; a
plain //e's `c000_r` has **no `$7E` case at all** and falls through to the
bare floating bus. POM2 answered on every IIe-class machine and returned a
clean `$00`/`$80` with bits 0-6 zeroed — a value the real bus never shows.
`Memory::softSwitchAccess` (the `$C078-$C07F` read branch) now gates on `iicProfile_` and ORs
`floatingBus() & 0x7F` in, and the read mirrors decode by parity like the
write side (even = RDIOUDIS; odd = RDDHIRES, bit 7 = !DHGR, also //c-only). Pinned by
`iic_ioudis_dhgr`. The sibling `$C060` read had lost the same bits while its
own `$C068` mirror kept them (`Memory::softSwitchAccess`, MAME
`apple2e.cpp:2177-2185`).

**VBLINT is read as of the access cycle** *(2026-11-07)*. On a //c `$C019`
is the latched VBL interrupt flag. POM2 sets that latch in
`advanceCyclesVideo()`, after the instruction, together with the IRQ line —
so a `LDA $C019` whose read cycle fell on or after the edge returned 0, the
interrupt was taken right after it, and a handler that acknowledges
(`BIT $C070`) cleared the flag before the next read. A poller with the
interrupt enabled therefore never saw bit 7: French Touch's DIGIDREAM SID
Voice Edition (DIX `DD2/main.a`, "wait for start of VBL (IIc specific) and
INT occurs", `LDA VERTBLANK / BPL`) froze on the //c, which is the browser's
default machine. On the silicon the LDA that straddles the edge reads the
flag set (the 6502 samples /IRQ on its penultimate cycle and still completes
the read), N survives the interrupt and the BPL falls through; the loop's
phase walks across the edge a cycle a frame (20280 mod 7 = 1). The //c
`$C019` read now counts an edge that falls inside the current instruction
(`videoAccessCycle()` against `vblFrameBase_ + 192·65` while `vblWasActive`
and the mask is armed); the IRQ line itself still rises at the instruction's
end, which is where POM2's instruction-granular core samples it (M6502.cpp,
"interrupt sampling is instruction-granular"). MAME's cycle-stepped m65c02
has the same observable order for free (`apple2e.cpp` @ 5346a8ce
:1397-1400). Pinned by `vbl_ioudis_annunciator` §5 and the corpus title
`dix-digidream-sid-iic`.

**The VBLINT edge is the //e's VBL edge plus 192 lines, to the cycle**
*(2026-11-08)*. [A] French Touch's `loader.a` (TIMERS_SYNC) syncs both
machines with one loop of 20279 cycles, one short of a PAL frame, so each
read lands one cycle earlier until it falls just before the edge:

- On a //e it reads VBLBAR, and finds the END of VBL ("IIe => START OF
  DISPLAY + 5").
- On a //c it reads VBLINT, and finds the START of VBL ("IIc => END OF
  DISPLAY + 5").

The //e path then waits 192 lines, so both launch T1 on the same cycle. In
POM2 the //e's exiting read is at line 311 cycle 64 and the //c's at line 191
cycle 64.

On the real DIX disk, a //c PAL with a Mockingboard 4c and a //e PAL land
every timer, both dejitter loops and Crazy Cycles II's page grid on the same
cycles (`grouik_sync_probe --iic`). OLDSKOOL's switches also land on the same
cycles on the //c's 65C02 and on the NMOS //e. On the 65C02, its
`LSR abs,X` takes 6 cycles, and the 1-cycle reserved NOP `$03` that follows it
(French Touch's "65C02 fix") restores the NMOS 7.

Pinned by `ft_loader_sync`, which runs the loop transcribed byte for byte. A
one-cycle shift of the //c edge fails it.

**The //c's ACIAs never read as the floating bus** *(2026-10-06)*. Its two
6551s (`$C098-$C09F` printer port, `$C0A8-$C0AF` modem port) are soldered
to the board, so when no slot-1/2 SSC models one (a hand-built bench, a card
that failed to plug) `Memory::memReadSlow` answers as an idle 6551 —
status `$70` (TDRE|DCD|DSR, no IRQ), every other register `$00`, A0-A1
decode only. The //c ROM polls both status registers on every IRQ, and a
video byte with bit 7 set read as a serial interrupt swallowed the mouse
VBL. Pinned by `iic_acia_idle`.

**LC reset state**: `lcWriteEnable=true`, `lcReadRam=false`,
`lcBank2Active=true`, `lcPrewrite=false` (Sather Fig 5.13; MAME
`apple2e.cpp:1227-1232 + :1492-1497`). Applied universally.

### Power-on RAM pattern

A `00 FF 00 FF …` fill (`Memory::clearRam()` on user RAM + LC + aux +
RamWorks), done at power-on / profile switch / cold boot only; soft + hard
resets preserve RAM. **It is a deterministic stand-in, not a measurement**
(regraded 2026-11-06 — the comment used to say real DRAM "settles into" it):

- [D] MAME `apple2.cpp:290-291` @ `mame0287` fills this way, since commit
  `b24ab572` (2019-02-17) — "AppleWin-like memory fill; fixes hang in Joust".
  Chosen to make a game start. AppleWin's own default is `FF FF 00 00`.
- [B] Sather, *Understanding the Apple II* p. 4-19: "at power up, much of RAM
  goes to a state of all zeroes" — a tendency, not a map.
- [A] Reports from real machines disagree with each other: a //c (ROM 4)
  holds `00` over `$xx00-$xx7F` and `FF` over `$xx80-$xxFF`; a Platinum //e
  `FF` on even pages, `00` on odd; two enhanced //e's two more patterns
  (N. Westgate's survey for AppleWin issue #206); one //e close to this fill.
  It depends on the DRAM maker and the board.
- [F] Any one machine's true pattern. Settled by: a RAM dump taken before the
  cold start runs, per machine.

What the fill is for: software that needs RAM non-uniform (Joust, Jigsaw and
Pooyan read `$4D-$4F`) and repeatable runs.

### Text/HGR row interleave (Woz DRAM-refresh trick)

- text: `addr = base + 0x80*(y%8) + 0x28*(y/8)`
- HGR:  `addr = base + 0x400*(y%8) + 0x80*((y/8)%8) + 0x28*(y/64)`

### Keyboard

Latch + strobe live in `pom2::Keyboard` under its own `mtx_`. UI
`queueKey()` sets strobe high. CPU reads `$C000` via `softSwitchAccess()` →
`Memory::readKeyLatch()` (`MemoryPaste.cpp`, the line-at-a-time paste hold) →
`Keyboard::readLatch()` (lock-free unless a paste byte is handed over).
Strobe stays high until `$C010`.

**A paste goes a line at a time** *(2026-10-31)*. After a pasted Return with
more queued, `Keyboard::pasteHeld()` holds the rest until `Memory::readKeyLatch`
(`MemoryPaste.cpp`) sees the text page (main + aux, sampled every 8192
cycles while the guest polls $C000) unchanged for 0.1 s, or 2 s pass. The
strobe alone outran the SoftCard II CP/M's 256-byte type-ahead ring (55 of
80 pasted lines arrived). No CPU wired = no time = no hold.

### Reset architecture

- **`resetSoftSwitches(warm = false)`** — the //e-class reset list:
  display state, LC flags, `iieMemMode`, `intC8Rom`, IOUDIS=true, AN0-AN2,
  the VBL IRQ. Forces `MF_INTCXROM` on //c-class (`iicProfile_`). With
  `warm`, TEXT and MIXED survive (DHGR/AN3 never does — Sather IIe p. 7-3),
  the //c ROMBANK and the RamWorks bank are kept, and only an in-flight
  paste is cancelled; cold, RamWorks returns to bank 0 and
  `keyboard_.powerOn()` runs. Cold callers: `coldBoot()`, `bootFromSlot()`,
  `pom2::switchProfile` (`ProfileSwitch.cpp`).
- **`resetSoftSwitchesWarm()`** — Ctrl-Reset / F11 / F12. On `iieMode` it
  runs `resetSoftSwitches(true)` (MAME `apple2e.cpp:1453-1508`). On II/II+
  it only cancels an in-flight paste — **LC, display switches, keyboard
  strobe and key byte all survive** ([B] Sather, *Understanding the Apple
  II* Fig. 7.7; MAME `apple2.cpp:325-331`). `hardReset()` uses this path
  too; the CPU side then zeroes A/X/Y, sets SP = $FF and P = $24 | I.

CPU side: `M6502::hardReset()` doesn't wipe stack `$0100-$01FF`
(MAME `reset_w` doesn't touch RAM); `M6502::softReset()` decrements
SP by 3 (faked-BRK reset semantic).

Boot priority is executed by the system ROM, not derived from the drive rack.
`boot_configuration` runs all nine profiles with real ROMs and distinct boot
sector markers. Original II has no autostart; II+ and unenhanced IIe scan
7 down to 1 with the four-byte signature (including `$Cn07=$3C`, which the
HDV card and the CFFA carry); Enhanced IIe accepts the three-byte dispatch
signature and therefore SmartPort cards too. A synthetic HDV/SmartPort card
with nothing to boot hands the scan on to the next slot down — see
[§ HDV boot failure](#hdv--smartport-synthetic-firmware-boot-failure).
The supplied SmartPort-capable //c ROM tries S6D1 then S5, not S6D2. The
//c+ tries Sony mechanisms in physical order, external SmartPort, then the
first 5.25-inch drive. PAL uses the same priorities as its NTSC counterpart.
These expectations describe the supplied ROMs, not every replacement ROM.

Use `pom2::bootMountedMedia(controller, slot, bay, error)` for commands that
promise to boot a particular image. The slot must come from the mount result
(including Liron), and the bay must come from the actual mounted location.
Slot boot entries select drive/unit 1; requests for another bay are refused.
Sony locations use slot -1 and their physical bay. The //c+ native SmartPort
entry requires reset-time RAM setup, so slot 5 uses a normal reset scan;
the helper refuses while Sony media would take priority. Refusals for bay
or priority preserve RAM, PC and run mode. `bootFromSlot` remains the lower
level slot-selection API; its failed signature check falls back to normal
autostart and returns false. Neither API guarantees the image contains a
valid boot loader.

Existing storage cards need the same reset visibility checks as automatic
provisioning: on every IIe profile, S3's motherboard ROM masks the card's
entry after reset. `SlotProvisioningCoordinator` rejects that target, as
does `bootMountedMedia` before changing RAM or PC. Slot Configuration's Boot
buttons use the latter and report failures. On slotless profiles, provisioning
selects the built-in S5 connector rather than an arbitrary host SmartPort card.
The real-ROM boot regression also resolves one saved storage plan through
`SlotConfigurationCoordinator`, the production factory and settings restore
on all nine profiles; the same disks boot differently according to the ROM.
The general HD mount route retains the same CFFA → HDV → SmartPort → Liron
preference as provisioning; a Liron-only configuration can mount and boot an
HD through its real firmware without adding another controller.

### Test/debug write helpers

`Memory::dataMutable()` is gone — the raw pointer let a stray poke
silently clobber ROM. Replacements: `writeRamUnchecked(addr, val)`
(`assert(addr < 0xC000)`, bypass IIe paging → main bank) for
targeted RAM pokes; `loadFlatTestImage(src, len)` (asserts
`testMode == true`) for Klaus 64 KB bulk loads.

**INTC8ROM latches on a `$C3xx` WRITE under INTCXROM too** *(2026-09-08,
bug hunt #8)*. The flip-flop is clocked by the address decode, not by R/W
(UTAIIe 5-28), so `memWriteSlow`'s INTCXROM branch handles the `$C3xx` case
before returning, as the read path does in every INTCXROM state — the
`$C100-$CFFF` window has no read/write asymmetry (INTC8ROM and the `$C800`
owner compared over every INTCXROM × SLOTC3ROM state). Pinned in
`iie_c8xx_smoke`.

## Display

Pure software renderer into 280×192 (or 560×192 in IIe 80-col, or a
card's own picture — 720×216 for a Videx Videoterm, see
[§ Videx Videoterm](#videx-videoterm-videxvideotermcard), 640×400 for a
VidHD's Super Hi-Res, see [§ VidHD](#vidhd-vidhdcard)
) RGBA. Reads `Memory::getDisplayState()` (mutex copy) + flat RAM.
UI uploads via `glTex(Sub)Image2D`. Text flash: on a //e the emulated
frame count (`frame_number() & 0x10`, 16-frame half period at the machine's
own 50/60 Hz); on a ][ / ][+ a 2 Hz 555 astable whatever the standard.

Ten `HiResMode`:
- `ColorNTSC` — 7-bit sliding artifact window →
  `kArtifactColorLut[2][128]` (verbatim MAME
  `apple2video.cpp:376-419`) rotated by `rotl4b(absX)` → lo-res
  palette; 560 sub-pixels pair-averaged to 280 (MAME
  `composite_color_mode=0`).
- `ColorCompMedium` (=1), `ColorComp4Bit` (=2, no artifact).
- `ChatMauveRGB` — only with `LeChatMauveCard`.
- `ColorCompositeOE` — OpenEmulator-style true NTSC simulation
  via GLSL shader (see § Composite NTSC shader below).
- `ColorCompositeOECpu` — the same OpenEmulator composite demod run
  on the CPU into the RGBA framebuffer (no GLSL fallback). Honours the
  same demod knobs as the GPU shader (hue / Sharpness / PAL / textSharp,
  mirrored via `setOeDemodParams`); pinned pixel-identical by
  `oe_demod_gpu_cpu_parity`.
- `MonoWhite` / `MonoGreen` (P31) / `MonoAmber` (history-buffer
  lerp).
- `ColorAppleWin` — AppleWin-style IIR-based NTSC simulation
  via 4-phase × 4096-entry CPU LUT (see § AppleWin NTSC below).

The deep per-mode comparison with each origin source — algorithm
provenance, deviations, pinned tests and side-by-side captures —
lives in [`docs/graphics_modes_comparison.md`](docs/graphics_modes_comparison.md).

### Character generators, and the Videx LOWER CASE CHIP

*(Not to be confused with the Videx **Videoterm**, the 80-column card with
its own character generators — [§ Videx Videoterm](#videx-videoterm-videxvideotermcard).)*

**French Touch custom char ROM + AN2 dual-bank** (2026-09-02): the Unenhanced
//e the French Touch corpus targets has no MouseText, so demos that draw block
art bring their own character generator. "Block ASCII Anthology" ships
`eprom2164.bin` (8 KB) and uses TWO fonts — a normal-text intro and block-glyph
art — switching between them at runtime the way a localized //e does: the char
ROM's A12 is wired to **annunciator 2**, so `$C05C` (AN2 off) / `$C05D` (AN2
on) flips the whole font (apple2history.org ch.12; the Japanese katakana toggle
is the canonical case). `Memory::loadCharRom` with a sentinel `bank = -1` keeps
both 4 KB sets (each normalised); `charRomActiveData()` / `charRomActiveSize()`
return the live set from the AN2 state, and the text renderer + frame-cache key
follow it so an AN2 flip re-renders. Catalog entry `//e — French Touch (Block
ASCII custom)` (key `iie_ft_block`, `roms/apple2e_char_ft_blockascii.rom`).
A plain 4 KB ROM leaves AN2 a no-op (as on a US //e); the 342-0274-A FR/US
entries stay single-bank (`bank` 0/1). Pinned by `char_rom_catalog`.

**Two edited US Enhanced sets** (2026-09-17). `//e/c — US Enhanced (MouseText
IIgs)` (key `iie_us_mt_iigs`, `roms/apple2e_char_us_mt_iigs.rom`) is
342-0265-A with MouseText `$46/$47` replaced: the original's two-glyph
"running man" becomes the later MouseText's Return symbol and title-bar
stripes — the same glyphs as the IIgs character ROM (which stores that block
bit-inverted at `$200`). `//e/c — ReActive (custom)` (key `iie_reactive`,
`roms/apple2e_char_reactive.rom`) is ReActiveMicro's ReActiveText: the same
`$46/$47`, 21 redrawn characters (`@ B D G J K V ! " ' * , 0 5 9 ; ? q r w`,
dotted zero), and **`$7F` DEL drawn as an Apple logo** instead of the
checkerboard — a program that shades with DEL shows apples. Neither touches
the upper 2 KB, which on a //e are the lo-res dot patterns, not glyphs.
`char_rom_catalog` pins both edits glyph by glyph.

**342-0274-A, enhanced or not.** MAME's `apple2eefr` loads
`342-0274-a.e9` (CRC32 `8f342081`), with MouseText in both banks: that is
`roms/342-0274-a.e9`. The UNENHANCED French //e part, MAME's `341-0163-a.e9`
(`apple2efr`, CRC32 `1824d614`, `BAD_DUMP` because it was rebuilt from the
enhanced one), is the same 8 KB with uppercase in `$40-$5F`. ReActiveMicro
labels that unenhanced dump "342-0274-A". Its FR bank is
`roms/apple2e_char_fr.rom` and its US bank is `apple2e_char_us_unenh.rom`,
so POM2 already has all of its glyphs.

Text glyphs come from a dumped character ROM (`Memory::loadCharRom`,
selectable per locale from `CharRomCatalog`). Two properties of a dump are
NOT knowable from its size, and POM2 used to guess both from it:

Both now live in `CharRomDump.h/.cpp` — a fact about FILES, not about the
memory map, and worth its own translation unit because two dumps of the same
size can need opposite treatment. `Memory::loadCharRom` opens, sizes and (for
an 8 KB international part) picks the bank; `pom2::normaliseCharRom` decides
the rest.

**The inverse/flash range.** In the 4 KB //e dumps and AppleWin's
`Apple2_Video.rom`, bit 7 of each byte marks the range that renders inverse.
The tracked 2 KB Videx LOWER CASE CHIP dump also carries that marker: all
512 bytes in glyphs `$40-$7F` have bit 7 set. `normaliseCharRom` scans the
first 1024 bytes and selects the marked rule. Only an unmarked 2 KB dump
uses the offset fallback (first 512 bytes). Getting this
backwards inverts the entire normal range — and because the glyph SHAPES are
unaffected, it is invisible in a screenshot of ordinary text.

**Whether there is lowercase.** POM2 once read "2 KB" as "no
lowercase" and folded a-z onto A-Z at render time
(`Apple2Display::lookupCsbitsGlyph`). That is correct for the stock
II/II+ generator and exactly wrong for the **Videx LOWER CASE CHIP**
(1980) — a drop-in replacement for the motherboard generator, also 2 KB,
whose entire reason to exist is those glyphs. The test comes from the Videx
manual's own description of the stock part: *"Characters 80 — BF are
identical to characters C0 — FF"*. A generator that adds lowercase breaks
that equality, so `loadCharRom` compares the two 512-byte blocks and
publishes the answer as `Memory::charRomHasLowercase()`. The display no
longer folds at all *(2026-09-08, bug hunt #10 — § Phosphor rules below)*:
it draws whatever the dump holds at the code, which on a stock 2513 is the
punctuation real hardware shows; only the tests read
`charRomHasLowercase()` now. Pinned by `videx_lowercase_char_rom`,
which runs both dumps and checks the equality, the bit order and the ranges.

Catalog key `videx_lc`, file `roms/Videx Lower Case Chip ROM.bin`. The chip
is a II/II+ part: on a //e lowercase is already in the machine.

### DHGR (IIe, `eightyCol && hiRes && dhgr && !textMode`)

`renderDhgr` interleaves aux (dots `c*14..+6`) with main (`+7..+13`)
per byte → 560-dot stream. Three color paths (the composite one matching
MAME `apple2video.cpp`; the Chat Mauve one deliberately not, see below):

- **`ColorNTSC`** — composite artifact: 7-bit sliding window over
  560 dots → `kArtifactColorLut[128]` → `rotl4b(value, absX+1)` →
  4-bit lo-res palette. `+1` = MAME `is_80_column=1` in
  `render_line_artifact_color`. Per-pixel decode.
- **`ChatMauveRGB`** — the RGB card's clean decode; every rule is the
  card's, see [§ Le Chat Mauve](#le-chat-mauve-lechatmauvecard) below.
  `renderDhgr` asks `chatMauve->dhgrMode()` and paints COL140 (4-dot cells,
  nibble rotl 1 → `kChatMauveLoResPalette`), BW560, the per-dot **mixed**
  mux, the Video-7's 160 chunky, or hands the Eve's COL280A/B / CP280 /
  blank to their own painters.
- **`Mono*`** — native 560-dot luminance × tint; HGR, GR, DHGR and
  DLGR share the 560-wide phosphor history. HGR retains the half-dot delay.

Mixed = DHGR top 160 + 80-col text bottom 4 rows.

**Colour TEXT with an RGB card** (`renderTextChatMauveFgBg`): 40-col,
char code from main, the aux byte at the same address holds the cell's two
lo-res colours — the Video-7 puts the foreground in the high nibble, the Eve
(TXT16) the background; `auxHiIsForeground` picks. 7-bit glyph doubled to
14 dots. Port of MAME `text_update` (`:788-791`) + `render_line_color_array`
(`:571-583`) for the nibble math.

Pinned: `dhgr_render_smoke_test`, `video7_parity_smoke_test`,
`chatmauve_dot_rules`, `le_chat_mauve_smoke`, `dhgr_phase_signal_test`,
`dlgr_render_smoke_test`, and the `cm/<variant>/…` block of
`display_golden_hash_test`.

### Le Chat Mauve (`LeChatMauveCard`)

**Three rules from bug hunt #6** *(2026-09-08)*. `clockFifo` stamps the
latch ring with `Memory::videoAccessCycle()` — the data cycle the video events
carry, not the instruction start — so a frame whose first event is the
`$C05F` edge itself is clocked once (pinned by case 5 of
`chatmauve_latch_split`, which drives the stores through a real `M6502`).
*(2026-11-28)* Every latch move that is NOT a bus clock — the panel's
force-mode and re-arm, a model change (`setLatch`) — leaves an edge in the
ring too: a beam-raced frame seeds its replay from `latchBefore()`, not
`currentMode()`, so before this a forced mode showed only on event-free
frames and any frame with a soft-switch event reverted to the last bus value
(case 6 of `chatmauve_latch_split`). The Video-7's DIP-switch text colour is
in `renderStateKey`, so a paused static TEXT frame repaints when the panel
changes it (`le_chat_mauve_smoke` § 15).
And the card answers the
floating bus, not `$FF`, on `$C0F0-$C0FF` and `$C700-$C7FF` — it drives
nothing there. Pinned in `le_chat_mauve_smoke`.

**The RVB Graph, from its manual** *(2026-10-20)*. A control register at
`$C0F0 + S + U + K` (data `16·(15−CT)`: inverted text colour) and eight
write-only colour registers at `$C70F/$C71F/$C72F/$C73F − Bn` (data
`15−Cn`): Cn colours an isolated dot by position (column parity + bit 7),
Bn a run by its leftmost dot. S = dotted lines / four-colour system,
U = use the registers (else usual colours with white = CT), K = lock the
registers and make RESET ignore the card. `renderHiResRvbGraph` paints it;
`tintText` gives the text rows CT (shared with the Eve's TXTGREEN). The
earlier four-strobe model came from a forum thread about a different card.
**Since 2026-11-28, from its patent FR 2 509 560** (the card's whole TTL
schematic, read twice): the 0 before a lit dot takes the LEFT neighbour's C
colour, even after a run; the colour registers answer all of `$C700-$C7FF`
(A6/A7 not decoded) and a READ writes them too, as a read of `$C0Fx`
latches the control register (no R/W gate) — the floating bus still comes
back on the read; the card has its own palette (`kRvbGraphPalette`, its
resistor DAC; `chatMauvePalette()` picks it for lo-res, DHGR and the text
tint). Rules, grades and what stays [F]:
[chatmauve_plan § 3.6](docs/chatmauve_plan.md#36-the-rvb-graph-ii--ii).
**Slot 7 only** *(2026-11-29)*. [B] Its manual, ch. I / V: SYNC (pin 19) and
COLOR REF (pin 35) reach slot 7 alone, and every program writes its registers
there. `LeChatMauveCard::variantFitsSlot` is the one rule: Slot Config's model
combo shows the RVB Graph **disabled with that reason** outside slot 7 (not
hidden — the row says where the model goes, as the card shortcut menu's "slot
7 only" does), the Chat Mauve panel greys it on a card elsewhere, and
`DevicePanelCoordinator` refuses (and does not save) a request that gets
through. A configuration saved before the refusal — `chatmauve` in slot 3 with
`chatmauve_variant=rvb` — is **plugged as the Féline**
(`LeChatMauveCard::variantForSlot`), with a log line and a red note on the
Slot Config row; the setting is kept, so moving the card back to slot 7
restores the RVB Graph. [F] The Féline is a choice: a real RVB Graph in slot 3
gets no sync and no colour reference, which is not modelled. Pinned in
`le_chat_mauve_smoke` and `frontend_device_panel_concurrency`.

The French RGB adapters and their US cousin, as ONE card with a **variant**
(`chatmauve_variant` = `feline` | `iic` | `eve` | `video7` | `rvb`; a
//c-class profile is forced to `iic` whatever the setting, the others
default to `feline`). The research — manuals,
the Video-7 patent, the Eve's PLA dump, fenarinarsa's measurements, and
Purplesoft's own code — is `docs/chatmauve_plan.md`; this section is the
model as built (P0-P2, 2026-09-01).

**Division of labour.** The card owns the *state* — the patent's 2-bit mode
latch (AN3 clocks 80COL; POM2 clocks 80COL where AppleWin clocks /80COL, so
the enum numbering is the bit-inverse of AppleWin's for the same
`STA $C05E/$C05F` sequence), the Eve's eight switches and CPREG — and
answers three questions: `dhgrMode()` (what DHGR means after the variant's
fallbacks and the Eve's table IX-1), `hgrMode(an3On)`, `textMode(eightyCol,
an3On)`. `Apple2Display` routes on those answers (`renderInternalBandImpl`)
and owns the pixel rules — the Chat Mauve painters live in their own TU,
`Apple2Display_ChatMauve.cpp`, with the page/band helpers both TUs share in
`Apple2Display_Internal.h` (the file-size ratchet's first recorded win on
`Apple2Display.cpp`, 2713 → 2486 lines). `renderStateKey()` folds everything
that changes pixels without a video event into the text-frame skip key.

**The Féline / //c adapter rules** (== AppleWin `RGBMonitor.cpp`, itself
validated by fenarinarsa on a real //c adapter; pinned dot for dot by
`chatmauve_dot_rules` against ports of `UpdateHiResRGBCell` and
`UpdateDHiResCellRGB`):

- *HGR*: 140 cells of 2 dots aligned to the line, 3-dot window; `010` /
  `101` → the cell's colour (bank = bit 7 of the dot's OWN byte), anything
  else → its own bit. No half-dot shift, no fringing. The latch does not
  touch single HGR (AppleWin never consults it there — POM2 used to make HGR
  mono under BW560; gone). AN3 off → **mono** (`POKE -16290,0`).
- *DHGR mixed*: per-BYTE 560/140 mux over a free-running 4-dot cell latch.
  A colour cell that runs into a BW byte is **cut**; a BW byte that runs into
  a colour byte has its **last dot repeated** to the next cell boundary. The
  cell's colour is the raw stream's nibble on the grid wherever its bits
  come from. MAME's byte-level rule (partial cell painted from the mixed
  nibble) is what this replaced. `invertBit7` (Dragon Wars) flips the
  per-byte selector here and nowhere else.
- 160 chunky → COL140 (no such mode on the Chat Mauve boards).

**The Video-7** keeps the four patent modes (MAME `dhgr_update` rgbmode 0-3,
`video7_parity_smoke`), F/B text (AN3 off, 80COL off, hi = fg — MAME's `m_dhires`) and F/B HGR
when AN3 is off (MAME `hgr_update`'s `rgb_monitor && m_dhires && !m_80col`).

**The Eve.** Eight switches at the sixteen addresses `$C0B0-$C0BF` (slot 3's
window — the card plugs into slot 3 and the aux slot at once; `Memory`
forwards the window through `SlotBus::broadcastVideoSwitch{,Write}` only
while slot 3 is empty or holds the Chat Mauve): [B] a write sets a switch and
latches the byte into **CPREG**, all off at power-on, Ctrl-Reset clears them
unless LOCKRES (manual pp. 117-119); POM2 also decodes reads [F]. Modes from table IX-1 as **Purplesoft's `& GR 1..10`
switch tables** select them (`PURPLESOFT*` rev B, runtime `$E06F-$E0A0`):
AN3 on — 000 HRAPPLEII, 100 SPEC1, 110 SPEC2, 001 DASH, 011 HRBW; AN3 off —
000 COL140 (whatever the patent latch says while ENHRCPREG is on — [C] `& GR 6` leaves it at 00 and
expects COL140; with ENHRCPREG off the latch rules, [A] second-hand, plan
§ 6), 100 COL280A, 010 COL280B, 110 blank, 111 CP280 —
**no 80COL requirement** ([B] table IX-1 Note 2 only; [C] Purplesoft leaves
it at the `& TEXT` setting for mode 9): the Eve is the aux memory and has the
attribute byte regardless, only the 560-dot modes need 80COL's doubled shift
rate — and **011 BW560** ([B] the scan prints HR2+HR3 — the "HR3 alone" was
our misread — the same pair as HRBW). Beyond HR 000 the HR switches alone
select the DHGR mode (001 → BW560, 101 → COL140 [F]). TXT16 =
colour text with **hi nibble = background**, 80COL off, no AN3 condition;
TXTGREEN = a white → green pass over the text rows (40 and 80 col, the
mixed-mode band too). CP280 = the fg/bg HGR painter with the Eve's nibble
order; COL280A/B = the 560 stream in **2-dot cells** (code = dot + 2·next),
read off the bytes Purplesoft's `& PLOT` writes (plan § 6, closed);
SPEC1/SPEC2 = the LCM rule minus an isolated colour dot on white (`11011`)
and, for SPEC2, on black (`00100`) — 5-dot window, from the manual's prose
[F]; the PLA cannot settle it (P3 closed: a schematic, a board trace or an
owner's capture); DASH renders as HRAPPLEII for now.

**CPREG auto-write** is a `Memory` hook, not a video rule: `setAuxShadow`.
While TXT16 (text page) or ENHRCPREG (HGR page) is on and LOCKCPREG off, a
CPU write that lands in MAIN inside the page also deposits CPREG in AUX at
the same address — `PRINT` in colour, HPLOT in CP280, without the program
touching aux. Zero cost on the hot path: arming clears `writable[]` over the
page so `memWrite`'s own test sends the write to `memWriteSlow` (the write
watchpoints' trick); `ramWritable()` reports the page writable, and the two
diversions are pinned to coexist (`le_chat_mauve_smoke` § 7). The card
programs the hook from its switches (`setMemory` at plug time, disarmed on
unplug).

**Snapshot** blob v5 = latch + Eve switch byte + CPREG + the RVB Graph's
register file (a v4 blob's old strobe byte is dropped and the registers
restore to power-on); a v2 blob's two toggles land on TXT16 / TXTGREEN
(they were those switches under wrong labels). The
variant and `invertBit7` (setting `chatmauve_invert_bit7`, CLI
`--rgb-card-invert-bit7` — [D] AppleWin's Dragon Wars convenience: on a
real //c adapter Dragon Wars shows B&W) are user settings and stay out.

**UI**: the model is chosen in **Slot Configuration** — a "model" combo
under any slot row set to Le Chat Mauve, staged and applied like the slot
itself (persists `chatmauve_variant`); on a //c-class profile the row says
the model is fixed by the DB-15 connector (Adaptateur IIc — enforced at plug
time, whatever the setting says). The Chat Mauve panel also shows a live
variant combo, plus the latch, what the card decodes, and on the Eve the
eight switches (a click is a `STA $C0Bx`) with CPREG and whether the aux
shadow is armed.

**Beam-raced latch** (plan P6, first rung): the card appends a timestamped
(cycle, fifo-before/after) edge to a small ring at every clock, and
`forEachBeamSegment` replays the latch alongside DisplayState from the same
event log, so a mid-frame `$C05E/$C05F` reclock paints each band with the
latch of its own moment (`renderDhgr` reads the band's value through
`bandLatch_`/`dhgrModeFor`). Pinned by `chatmauve_latch_split`.

**Not yet** (plan P5-P6; P3 closed as bounded, P4 done): the Eve's `$C0Bx`
switches still land per frame (they push no video events); the PLS100 is
decoded but is a dot router — its colour semantics live downstream (plan
§ 3.5.1), so SPEC1/SPEC2 stay the manual's prose and DASH renders as
HRAPPLEII; the //c adapter's inferred-80COL quirk (P5) has no grounded
mechanism on record. The latch is re-armed to COL140 at power-on AND on
Ctrl-Reset on every variant ([D] AppleWin `RGB_ResetState`) — but the
patent powers up in 560 mono and a real //c adapter keeps its latch across a
reboot: since 2026-11-28 POM2 powers the latch up per variant (Video-7 560
mono, the others COL140) and leaves it alone on Ctrl-Reset — the ROM's reset
`$C05F` clocks it once with 80COL off when AN3 was low, as the real reset
does (plan § 3.1). The Eve takes the latch at HR 000 while ENHRCPREG is off
(table IX-1 when on — the AppleColor demo vs Purplesoft, plan § 6). The
Video-7's text colour is its DIP switches (`chatmauve_video7_text`), inverse
characters kept black and white. Arlequin's seven screens
and Extasie's mixed-DHGR title page are pinned by `chatmauve_feline_screens`.
`tests/purplesoft_eve_probe.cpp` boots the maker's demo disks
(Purplesoft, Extasie, Arlequin via `POM2_PROBE_DISK`) for the visual
check (see `docs/test_corpus.md` § 5).

### DLGR (IIe, `eightyCol && !hiRes && dhgr && !textMode`)

`renderLoResDouble` — 80 cells, aux nibble `rotl4(NIBBLE(aux),1)` +
main nibble for the RGB block painter, 560-wide frame80. Mixed = DLGR top
40 block-rows + 80-col text bottom 4 rows. Pinned: `dlgr_render_smoke`,
goldens `iie/dlgr` + `iie/dlgrmixed` in `display_golden_hash_test`.

**The DLGR bit stream is MAME's word builder, and the rotation belongs
to the colour path only** *(2026-09-09, bug hunt #15)*. MAME
`lores_update<Double>` serialises `aux = (nib*0x111)&0x7f` → dot absX =
`aNib[absX & 3]` and `main = (nib*0x0880)&0x3f80` → dot absX =
`mNib[(absX+1) & 3]`, then demodulates with `is_80_column = true` — the
`+1` that turns `aNib[absX&3]` into the block colour `rotl4(aNib,1)`.
So the bit stream (mono painter and `fillCompositeSignal`) is raw and the
lo-res branch of `paintSignalBand` sets `signalPhaseOffset_` for DLGR, as
the DHGR branch always did; baking `rotl4` into the stream instead puts the
mono dots and the composite signal one 560-dot column off MAME's. The RGB
block painter applies the rotation. Pinned by `dlgr_mame_phase` (signal and
MonoWhite frame dot-for-dot against MAME's builder, the phase term, and
the block colours as a regression guard) and `dlgr_render_smoke`.
Observed, not changed: the II/II+ FLASH range blinks in antiphase with
MAME's (and with POM2's own //e); 80-column TEXT under the CPU demods keeps
phase 0 where MAME uses the 80-column term (no colour oracle: MAME renders
text monochrome). History: CHANGELOG 2026-09-09 (bug hunt #15).
The accompanying Videx marker finding is resolved as a documentation error:
the shipped dump takes the detected-marker branch; the offset fallback
remains valid for unmarked dumps.

### Beam-racing (mid-scanline soft switches)

**Three previous-frame leaks closed** *(2026-09-08, bug hunt #5)*, now
rules. (1) Events with `scanline >= kHeight` (VBL-stamped) belong to the
next frame — both replays (`renderBeamRacing`, `fillCompositeSignal`) skip
them, so `render()` must too — and the text band is kept only when the
signal builder left the mixed band black (`mixedBandLeftBlack_`, see below;
the first form read `endsMixedGfx`, the frame's end state). (2) A beam-raced frame
whose segments straddle the 280-wide (`frame`) and 560-wide (`frame80`)
buffers sets `force560_` (`renderBeamRacing` probes the segmentation first)
so `usesLegacyPath` sends every segment down the 560 path, as the Chat
Mauve latch split does. (3) `renderInternalSegment` bounds `frame80` +
`persistenceL80` per segment (the 280-wide `persistenceL` is gone), so a
mono per-line page split cannot ghost one segment's phosphor into the next.
And `patchMixedTextBand` takes the frame's events: when one lands inside
rows 160-191 it paints the band per beam segment through
`renderInternalSegment` with `force560_` set (frame80 is where the
composite output lives); a segment that is not mixed text is painted by the
RGB painter rather than the demod, the one remaining divergence and a
visible-but-correct one. All pinned by `display_beam_regressions`.

**The band's gate is what the signal builder blanked, not the frame's end
state** *(2026-09-09, bug hunt #12)*. `fillCompositeSignal` leaves
scanlines [160,192) black in `signalBuf` for every band that is mixed
*graphics* (crisp mono text is composited after demod), so the builder
records whether it did in `mixedBandLeftBlack_` (at both mixed-band exits
of `paintSignalBand`) and the three patch gates read that — not
`endsMixedGfx`, which is wrong for a frame that leaves mixed mode *inside*
the band (`$C052` at scanline 170, the French Touch raster shape).
`patchMixedTextBand` evaluates its `bandSplit` before consulting the end
state so the per-segment path is reachable. Pinned by
`mixed_band_beam_split` (HGR at five split lines, lo-res, DHGR, the OE-GPU
routing flag, two controls). `state.an3` is read by no painter (the RGB
card keeps its own latch); it is only carried to snapshots and to the SDK's
display view (`Pom2Core.cpp`).

`Memory` logs display soft-switch edges (`$C050-$C057`, `$C05E/$C05F`,
IIe `$C00C/$C00D` 80COL, `$C000/$C001` 80STORE, `$C00E/$C00F` ALTCHAR,
`$C05C/$C05D` AN2 for the dual-bank character ROM)
with CPU-cycle timestamps. `Apple2Display::render()` replays events per
scanline band via `renderInternalBand` when the log is non-empty;
otherwise it takes the fast single-state path. That state is
`getDisplayStateAtFrameStart()` from the first published frame onwards —
the bare `getDisplayState()` survives only as the pre-first-frame fallback
(`frameCounter == 0`, which is how the display tests drive the class with no
clock). **A stopped machine publishes no frames**, so since 2026-09-07 both
paths run the frame-start state through
`Apple2Display::applyIdleSwitchOverride` (`Apple2Display.cpp`): while
`cpuIdle_`, it diffs the live `mem.getDisplayState()` against the snapshot
taken at the last run (`liveStateAtRun_`) and folds only the changed mode
fields — `textMode, mixedMode, page2, hiRes, eightyCol, an3, altChar, dhgr,
eightyStore` — onto the published state. Without it a `$C051` poked from the
debugger or the memory editor changed the content but never the mode.

**The idle gate is the published frame index, not the cycle counter**
*(2026-09-07)*. A **Step** — 2 to 7 cycles — publishes *nothing*, so it must
not refresh `liveStateAtRun_` and switch the override off. The gate is
`frameCounter` — the emulated video-frame index,
`cycles / (65 × scanlinesPerFrame)` — compared against `lastRenderFrame_`
(the `cpuIdle_` gate in `Apple2Display::render`), so stepping keeps the
override and only real running drops it. Pinned by
`display_persistence_smoke`.

**Per-video-frame publication (not per-tick)** *(2026-06-10)*. Recording is
continuous: `Memory::advanceCycles` **publishes** the completed
`{displayAtFrameStart_, events}` pair at each video-frame boundary (65 × 262 NTSC /
312 PAL cycles), and `takeVideoEvents()` returns a *copy* of the last published
frame. This replaced an earlier model that opened the log per worker CPU tick
(`beginVideoEventFrame`) and let the UI *steal* it at vsync — under PAL the
worker runs 50 Hz and the UI 60 Hz, so ~1 UI render in 6 fell twice inside one
tick and saw an **empty** log (→ `renderInternal`, no splits) → mid-scanline
effects (French Touch *Mad Effect*) flickered at the 50/60 beat. Publishing on
the video-frame boundary decouples the log from both the worker's CPU budget
(17045/20313 then; one video frame per tick, ending on the boundary, since
2026-11-07 — CpuClock.h) and the UI's vsync; the UI re-renders the same
published frame when no new one exists (replay is deterministic + idempotent). A
reset purges both logs (no ghost replay against the wiped state). The legacy
synchronous bracket (`beginVideoEventFrame` + `takeVideoEvents` *moves* the log,
gated by `legacyEventBracket_`) is kept for the headless render tests. Pinned by
`video_event_publish`.

**Double-buffer page flips vs beam-raced page splits** *(2026-06-10)*. Replay
reads RAM at *render* time, not *beam* time — correct only while RAM is static
across the frame. Double-buffer games (DROL flips `$C054/$C055` every ~4 frames,
unsynced, drifting through the visible band) break that: the band above a
mid-frame flip would render from the page the game is **already redrawing**
(half-erased sprites → strong flicker, worse than real hardware's subtle tear).
`forEachBeamSegment` detects this — a frame whose PAGE2 events all go ONE
direction is a buffer flip → apply the final page **frame-wide** (the displayed
page at frame end is the freshly completed buffer, exactly what RAM holds) and
drop the events; a frame that flips BOTH directions (DIX MODPAGE: page 1 left,
page 2 right of the same line) keeps the exact replay. Pinned by
`drol_pageflip_render`; `dix_modpage_split` unchanged. That shortcut is now
only the fallback for frames the video write log (below) cannot describe.

**Beam-time RAM: the video write log** *(2026-10-21)*. The real fix for the
above. The scanner fetches RAM during the scan (Sather, *Understanding the
Apple II* ch. 3 / *IIe* ch. 5): 40 bytes per line, from cycle 25 of each
65-cycle line, so a byte written after the beam passed its line shows next
frame. pom2games' DIRTBIKE flips more than once per frame, which beats the
one-way shortcut, and flickered.

- **Logging** (`Memory.h` § Video write log, `MemoryVideoLog.cpp`): while
  armed, every CPU write to `$0400-$0BFF` / `$2000-$5FFF` is logged {cycle,
  old, new}. That covers main RAM, the aux bank the scanner reads
  (`videoAuxData`; RamWorks banks other than 0 are skipped) and the Eve's
  CPREG auto-write. It costs the fast path nothing: arming clears
  `writable[]` over those pages, the same diversion the write watch and the
  aux shadow use, and `MemoryWatch.cpp` keeps the three from re-enabling
  each other's pages.
- **Arming:** a published frame with any soft-switch event arms the log;
  `kVideoLogQuietFrames` (600) frames without one disarm it. Each
  publication trims the entries older than the published frame.
- **Painting:** `Apple2Display::BeamTimeRam` (`Apple2Display_Beam.cpp`) wraps
  one `render()`, under the state lock the paint already holds.
  `videoRewindBegin` validates the log (armed before the frame started; the
  newest byte per address still matches RAM; no clock rollback). It then
  undoes every write since the frame start and gives each write its *cut*:
  the first line whose fetch sees it, by line, and by byte column on the
  line where the write happened. A `Cut` video event per such line makes
  `forEachBeamSegment` start a band there. Its `beforeBand` hook
  (`videoRewindTo`) moves RAM to each band, both directions, for the RGBA,
  composite and mixed-band replays alike. The destructor re-applies
  everything, so RAM comes back bit-exact.
- **Pause:** retain beam-time RAM if the CPU stops with no host edit.
  While the log is armed, the display keeps 36 KiB of live main/aux video
  inputs to distinguish pausing from a debugger edit. Changed RAM, changed
  switches or a single step use live RAM immediately. Pausing OLDSKOOL on
  //c used to change 924 pixels of the last published picture; the same
  run now changes zero (`drol_pageflip_render` also pins host edits).
- **Frames with no soft-switch event** stay on the full-frame paths
  (`renderInternalBeamTime`, and the composite full-frame band), cut into
  `beamCuts_` bands, so their buffer domain does not change. Only writes into
  a page the frame shows cut a band there. A Cut event would send them down
  the replay, which under Le Chat Mauve paints plain 40-column text in the 560
  domain: the picture is the same, but the buffer alternated per frame
  (caught by `purplesoft_eve_screens`, on the //e ROM's cursor blink).
- **Effect:** with the log valid, the one-way page-flip shortcut stands down,
  and a lone mid-frame flip now shows the tear a real Apple II shows.
- Pinned by `drol_pageflip_render`: the DIRTBIKE flip-then-redraw case, and a
  write into the visible page racing the beam.

**Composite signal also beam-races.** `render()` now takes the event log
*once* and hands it to `fillCompositeSignal(mem, events)` as well as the RGBA
path, so mid-scanline switches land in the 14.318 MHz waveform the composite
modes (`ColorCompositeOE` GPU, `ColorCompositeOECpu`, `ColorAppleWin`)
consume — not just the LUT framebuffer. `fillCompositeSignal` drives the SAME
`forEachBeamSegment` decomposition the RGBA path uses (see below): it zeroes
`signalBuf`, starts from `getDisplayStateAtFrameStart()` + `applyIdleSwitchOverride`, and for each band ×
column segment sets the mutable local `state` (the per-mode paint helpers
capture it by reference) and calls `paintSignalBand(y0, y1, col0, col1)`,
reusing the same `bandRows`/`bandScanlines` clipping as `renderInternalBand`.
Empty log → `paintSignalBand(0, 192, 0, 40)`, byte-identical to the old
whole-frame dispatch (the OE GPU/CPU parity goldens are unchanged). The phase is
recorded per scanline (`signalPhaseRow_`, DISPLAY-004); the GPU shader has
one uniform, so a frame whose rows differ in phase is demodulated on the CPU,
row by row. Lo-res bands clip at block-row (4-scanline) granularity, same as the RGBA path.
Pinned by `beam_race_composite` (vertical TEXT/HGR split at scanline 96) and
`horizontal_split_composite` (per-scanline column strip → HGR waveform left,
TEXT waveform right, same line).

**Horizontal (mid-scanline-column) splits** *(RGBA done 2026-06-09; composite
done 2026-06-09)*. Both replays now resolve switches **per byte column**.
`VideoEvent.emuCycle` (`Memory.h`) already carries the CPU cycle — only the
horizontal position was discarded — so `Apple2Display::frameCycleToPos(emuCycle)`
maps it to `{scanline, byteCol}` with `byteCol = clamp((emuCycle % 65) − 24, 0,
40)` (the 40-byte visible window opens at horizontal cycle 25; the −24 is one
cycle earlier because the scanner latches a byte in phi1 of the cycle whose phi2
the CPU uses, calibrated on MAD EFFECT's `$C055`). **Per-kind offset**
(`Apple2Display_Beam.cpp::beamColForEvent`; current since **2026-11-08**):

| Switch | Column | Why |
|---|---|---|
| PAGE2 `$C054/$C055`, 80STORE, HiRes `$C056/$C057`, 80COL `$C00C/$C00D` | `hpos − 24` | they reach the byte fetched in the NEXT cycle, as a store to video RAM does |
| DHIRES / AN3 `$C05E/$C05F`, 80COL on (double hi-res on/off) | `hpos − 24` | with them; checked by eye on OLDSKOOL, not measured |
| DHIRES / AN3 `$C05E/$C05F`, 80COL off (HGR half-dot mask) | `hpos − 25` | the byte fetched IN the access cycle: [A] logic analyser, below |
| TEXT `$C050/$C051`, MIXED `$C052/$C053`, ALTCHAR | `hpos − 23` | one cycle after a PAGE2 flip on the same cycle |

**Re-anchored on 2026-11-08 (evening), every kind one column right, together
with a one-cycle lead on `$C019` and the //c's VBLINT.** The values in the
history below (−25 / −24) are the same placements in the old convention. [A]
arekkusu42's BEAMPOS (VidModes disk, 2026-04-21) compares the `$C019` edge
with the floating bus, two reads POM2 stamps alike, and failed by exactly one
cycle on every //e and on the //c: the CPU reads in PHASE 0, after the
scanner's counters advanced. With the lead it passes, and so does its
FLOATBUS disk (nine spot checks per machine), on //e unenhanced and enhanced,
//c, PAL and NTSC. Since every French Touch part syncs on `$C019`, its code
now runs one cycle earlier; moving the columns one right cancels that, and
the corpus frames of DIX (menu, the automatic tour's 16 parts, OLDSKOOL and
DIGIDREAM SID on the //c) reappear **pixel for pixel**, only at a slightly
different instant. The new convention is also the absolute one the logic
analyser gives (below): a flip in bus cycle N reaches the byte fetched in
N + 1, `hpos − 24`, the rule video-RAM stores always had.
The user then ran DIX by eye in POM2 on the //c PAL with the re-anchored
build, the same day: "DIX est excellent" (a visual check of the emulator,
not a hardware measurement).

The TEXT/MIXED lag behind PAGE2 is the measured part: [A] tomcw, AppleWin
GH#656, real //e PAL photos; [B] Sather, *Understanding the Apple IIe*
p. 8-12 (GR delayed two scanner clocks); audit
`docs/audits/parite-apple2video-2026-11-01.md`. Where PAGE2 itself sits was
re-derived on 2026-11-08 from French Touch's DIX, the release built for real
PAL machines, with `grouik_sync_probe` (target `probes`). French Touch's
timings were tuned on the real machines, so they are graded [A] (CLAUDE.md):

- [A] Crazy Cycles II part 1 draws 8 cells × 5 bytes with PAGE2 flips 5
  cycles apart. At −24 every boundary sat one column right, leaving a sliver
  at column 0 and a 4-byte last cell. At −25 every flip is at cell phase 0.
- [A] Mad Effect's silhouette edges sweep beam cycles 40-64, and they all
  land on screen only for an offset of exactly 25.
- OLDSKOOL FORT ET VERT's only mid-line switches are HiRes at cycles 25/26.
  With both switches at −24 it sat 2 columns off, and still 1 column off
  with PAGE2 alone moved.

The user checked both by eye in POM2 with PAGE2 + HiRes at −25 (a visual
check, not a hardware measurement): OLDSKOOL is "parfait" on the
unenhanced //e PAL (it is 6502-only), Mad Effect is "parfait", and
Mad Effect 2 (whose first column was broken) and Crazy Cycles II are
"parfaitement calé", and Crazy Cycles "marche parfaitement".

**History**, so nobody re-tunes against one demo again:

- −24 for PAGE2 was calibrated on 2026-07-31 against a standalone
  `MADEF.dsk` of unknown build. Its source ships both a "REAL PAL" and an
  AppleWin `RET_VBL`.
- HiRes was pulled back from −25 on 2026-09-02 against that same −24 chain.

Do not move a single kind against a single demo: calibrate all of French
Touch's parts at once with `grouik_sync_probe`.

**Measured on the silicon** *(2026-11-08)*: logic-analyser traces of a real PAL
//e rev B ([A] S. Champailler, Accurapple `composite/tests/logic_ana` @
69f45f3) give the per-kind order directly. After the soft-switch access cycle,
LORES/HIRES change the LS166's load on the 3rd LDPS, TEXT on the 4th (GR+2
moves 2.41 µs after the access), and 80COL's first or last aux load belongs to
the 3rd. So 80COL joined PAGE2/HiRes; it had fallen to TEXT's rule, one
column late. Pinned by `raster_switch_kind_offset`.
AN3 is the one kind whose column depends on the state. With 80COL off it only
masks HGR's half-dot delay (bit 7), and the trace `test_p_line88.lac`
(Accurapple's `multi_tests.s` test_P: `LDA AN3OFF / LDA $01 / LDA AN3ON` mid-line
in HGR) shows the IOU's AN3 pin move 0.8 µs into the access and the first
byte delayed again after AN3ON on the 2nd LDPS from the access — the byte
fetched in that cycle, one column left of PAGE2. With 80COL on, AN3 starts or
stops the aux loads, which follow 80COL's schedule; that case keeps PAGE2's
column. `beamColForEvent` gets the 80COL state of the event's own moment
from a pre-pass in time order.
**The lo-res twin: 7M LORES** *(2026-11-28)*. The same AN3-low-with-80COL-off
in LORES graphics is a mode of its own: [B] Sather, *Understanding the Apple
IIe*, p. 8-22 — "an abnormal undelayed 7M LORES mode can be selected by
resetting 80COL and bringing FRCTXT' low", the lo-res pattern shifted at
HIRES40 speed: fragmented blocks, except 0000 black, 1111 white, 0101
violet/green and 1010 green/violet by column parity. POM2 used to draw an
ordinary lo-res there. It now draws what the shift register sees — one
undelayed HGR byte per column, bit k = nibble bit (2c + k) & 3
(`sevenMLoresByte`, `Apple2VideoDecode.h`; [D] AppleWin @ 98b72658
`updateScreenDoubleLores40` builds the same bytes) — through the HGR
painters, so every pipeline (LUT, mono, composite signal, the beam-split
bands) gives it the HIRES40 colours (`Apple2Display_LoRes7M.cpp`). [F] the
bit order inside the 7 MHz load is derived, not measured; a capture of
Accurapple's `multi_mode.s` TEST 8 (LORES40 ↔ LORES7M) on a real //e would
settle it. A Le Chat Mauve keeps its lo-res decode [F]. Not modelled:
Sather's other way in, holding CONTROL-RESET over a lo-res screen. Pinned
by `dlgr_render_smoke` (§ 7M LORES).
The stale T1CL/T2CL "IRL" comments in `loader.a` predate the current 13-cycle
PHA prologue. Corrected for it, their ranges are $0A..$11 and $D0..$D7, and
POM2's reads fall inside them.
The HiRes/PAGE2 half is pinned by `raster_switch_kind_offset`; the AN3/DHGR −1 is
validated against the live demo. The shared
`forEachBeamSegment(frameStart, events, paint)` builds, per visible scanline, the
ordered list of column segments `[col0, col1)` + the display state across each
(an event subdivides its line at `byteCol`; the end-of-line state carries down),
**merges vertically-adjacent scanlines with identical segmentation into a band**,
and invokes `paint(state, y0, y1, col0, col1)` per band × segment. The RGBA path
paints through `renderInternalSegment`; the composite path through
`paintSignalBand` — one decomposition, so the two can never diverge. The merge is
what lets the common case — a program re-flipping `$C050/$C051` every scanline to
hold a vertical strip — render whole text/lo-res rows cleanly (a lone 1-scanline
segment would quantize away under `bandRows`). `render{Text,HiRes,LoRes}` and the
composite `paintText40`/`paintHgr`/`paintLoRes40` painters gained `col0,col1`
bounds (default full = byte-identical to before): text / lo-res bound their column
loop; hi-res decodes the whole scanline (the NTSC artifact sliding window keeps
its neighbour-byte context) and clips only the write-back + mono persistence. An
event-free run of scanlines collapses to one full-width paint — so existing demos
do not regress (`display_golden_hash`, `beam_race_composite`, OE parity goldens
unchanged). Pinned by `horizontal_split` (RGBA) and `horizontal_split_composite`
(signal): lower band re-flips every scanline → left window == HGR reference,
right window == TEXT reference on the same line. The per-kind column offset is
pinned separately by `raster_switch_kind_offset` (a mid-line HiRes split lands
on the same byte column as a PAGE2 split on the same cycle).

The **560-wide IIe / Le Chat Mauve modes** (80-col text, DHGR, DLGR, Chat Mauve)
also split mid-line, in both outputs:
- **RGBA** (`frame80`): the LUT painters (`renderDhgr` etc.) carry cross-column
  context across several sub-paths, so threading `[col0,col1)` through each would
  be brittle. Instead `renderInternalSegment`, for a non-legacy segment,
  snapshots the band of `frame80` (+ the `persistenceL80` mono history), paints
  it **full width** through `renderInternalBand`, then restores the columns
  OUTSIDE the `[col0·14, col1·14)` window. This composes correctly across several
  560-wide segments on one line — each restores what it does not own, so a
  column's final value is whatever its owning segment painted — and keeps each
  painter's full neighbour context.
- **Composite signal** (`signalBuf`): the signal builders (`paintText80`,
  `paintDhgr`, `paintLoResDouble`) are simple per-column bit emitters (no NTSC
  artifact window — the shader demodulates downstream), so they take `[col0,col1)`
  bounds **directly**, and the split lands in the OE/AppleWin demod picture too.

Pinned by `horizontal_split_560`, which checks the IIe "DHGR left, 80-col text
right, same line" split in *both* the RGBA framebuffer and the composite signal.
**Scope-out:** the exact transition cycle within a character clock is a later
refinement. (A frame that MIXES 280-wide and 560-wide segments is no longer
undefined: `renderBeamRacing` pins it to the 560 domain with `force560_`, see
§ Beam-racing above.)

### 80-col text

Aux RAM (cells 0,2,…) interleaved with main (1,3,…) into 560-wide
frame. Mixed (HIRES+80COL+MIXED): HGR top 20 rows doubled, 80-col
rows 20..23 overlay. ALTCHAR selects MouseText from a 4 KB //e character
ROM; no-op against the built-in fallback.

### Videx Videoterm (`VidexVideotermCard`)

**Upstream state of the HD6845S model (`Hd6845Crtc`), as of 2026-11-01** —
`docs/audits/parite-mc6845-2026-11-01.md`, 12 citations, no pin. MAME's
`mc6845.cpp` since `mame0287`:

| Upstream commit | Date | What | Taken by POM2? |
|---|---|---|---|
| `200b348f59` (= `mame0287`) | 2025-08-22 | Stops resetting the line counter on a parameter change | Not applicable — no raster timer here |
| `63f4974686` … `11aba59d10` | 2026-07 → 09 | Reorganisation, `started()`, attotime, `map()` | Not applicable (no effect on the model) |
| `0b45ad90c8` | 2026-10-12 | Interlaced half-frames for the `mos8563` (opt-in) | **Done for the HD6845S** on 2026-11-01 — `fieldRateHz()`, see below |
| `f284e97683` | 2026-10-29 | R1/R6 = 0: black screen, sync kept | Equivalent already: `paintPicture` paints black when `cols <= 0 \|\| rows <= 0` |

Three behaviours were corrected from the Hitachi documents, not from MAME:
[B] U70 data book (1985) p. 451 and p. 463, a RES leaves R0-R17 unchanged,
so the cursor address R14/R15 survives a reset (`reset()` now clears only
the address register, which is not in R0-R17 — that part is [F]); pp.
456-457, in interlace sync & video each field shows only the even or only
the odd rasters, so the blink counts **fields** (`fieldRateHz()`, both Videx
cards clock from it; frames before, blinking at half speed); and p. 454
Table 7 with HLN014 Tables 6-1/6-3 put the "16 or 32 field period" over
light **plus** dark, so the blink bit is 3 or 4 of the field counter, not
4 or 5. No HD6845S was measured; phase unknown.

**Card Monitor** *(2026-10-31)*. What reaches the screen when a card has
its own picture is `Apple2Display::CardMonitor`: `Auto` (the card's rule —
the Videoterm's Soft Video Switch, TEXT + AN0, from Videx's SVS-000
schematic), `Apple` or `Card` (a manual switch, or a monitor cabled to one
source: Merlin's `VID 0` leaves AN0 up, and on the real machine the stale 80
columns stay). The Card Monitor panel sets it (`card_monitor_switch`) and
shows the card's picture in its own window — Apple video + the panel is two
monitors. **It is a tab beside the Apple II Screen**: every dock preset puts
`###cardMonitor` in the screen's node, and on first appearance in an existing
layout it joins that node (`SetNextWindowDockID`, FirstUseEver). Plugging a
card that has a picture opens it; the Apple II Screen stays the selected tab —
at startup and after such a plug (`focusScreenFrames_`) — and has no close
button. Any rearrangement is ImGui's and is saved in `imgui.ini`. Checked on
a real run: both windows in one node, the node's selected tab the screen's
(ImGui's CRC32C TabId `0x552F64CB`). After sbabcoc's ReplicApple2Plus. SETUP's "already initialised"
marker (`$077B AND $F8 = $30` skips the 6845) is pinned both ways in
`videx_videoterm_boot`: POM2's power-on `$FF` never trips it; planted, the
real firmware skips.

*(2026-09-29)* Catalog key `videoterm`. A port of MAME `a2bus_videx80_device`
(`src/devices/bus/a2bus/a2videoterm.cpp`) plus the one thing MAME does not
model: which picture the monitor shows.

**Files.** `Hd6845Crtc.h/.cpp` — the HD6845S register file only (MAME
`mc6845.cpp` @ dc524e15, re-pinned 2026-11-28 — the numbers here before named
no revision: masks `register_w` 218-280, readable R12-R17 `register_r`
195-215, `device_reset` 1082-1108, HD `check_cursor_visible` 568-591, blink
`update_cursor_state` 815-843). No raster timer: the frame is painted whole, and the blink phase is
a pure function of the CRTC frame index derived from `emuCycles`
(`crtcFrameAt`: `emuCycles × frameHz / cpuHz`, frameHz = 17.43 MHz / 9 /
((R0+1)·((R4+1)·(R9+1)+R5)) — 60.07 Hz with the 60 Hz table), so a paused
machine's cursor freezes and a rewind restores the phase of its moment.
`VidexVideotermCard.h/.cpp` — the `SlotPeripheral` and its painter.
`CardVideoSource.h` — the abstract seam the display calls.

**Bus map** (a2videoterm.cpp:379-471). Any `$C0nX` access, read or write,
selects the VRAM quarter `((low4 >> 2) & 3) × 512`; `$C0n0` W = 6845 address
latch, `$C0n1` R/W = the register (offset 0 is *not* a status read on this
card). `$CnXX` = firmware[`$300` + low byte], writes ignored.
`$C800-$CBFF` = firmware[0..`$3FF`], `$CC00-$CDFF` = the 512-byte VRAM window,
`$CE00-$CFFF` open bus. `takesC800()` true (:122). `onReset` = MAME
`device_reset` (bank 0) + `reset_from_bus` (6845 reset). The v2.4 firmware
hard-codes `$C0B0/$C0B1`, so it only works in **slot 3**; the Slot Config row
says so in red anywhere else (the card itself decodes in any slot). A foreign
card in slot 3 already blocks the Chat Mauve Eve's `$C0B0-$C0BF` window
(`Memory::chatMauveBlockedBySlot3`), the Videoterm included.

**Picture** (`paintPicture`, a port of `crtc_update_row` :473-500 walked the
way `draw_scanline` walks a frame, mc6845.cpp:815-852): 720 × 216 (MAME's
visible area, `set_raw(..., 720, ..., 216)` :200). Character (row, col) =
VRAM[(R12:R13 + row·R1 + col) & `$7FF`]; 16 bytes per glyph, the byte index
is the raster (R9 = 8 → 9 rasters); 9 dots per cell = bits 7..0 then bit 0
**again**; VRAM bit 7 selects the alternate set; the cursor inverts its whole
cell on rasters R10..R11. Outside R1 × R6 rows the picture is black.

**Character sets.** `normal.bin` is required; the alternate set is `4.ic4.bin`
(MAME's default, inverse video) when present, else derived as `~normal` —
exactly `4.ic4.bin` on every raster the card displays (0-8), checked byte for
byte against the MAME set. The ten other MAME sets (APL, Epson, French,
German, Katakana, …) are not offered yet.

**The soft video switch.** MAME gives the card its own screen. On a real
machine the card's output went to the monitor while the Apple was in TEXT
with **AN0** set: the firmware's init ends `STA $C059` (vterm24.dis
`LC82A`), its re-entry does it again (`LCA89`), the return-to-40 escape does
`STA $C058` (`LC987`), and the ][+ RESET handler reads `$C058` (Autostart
`$FA6F`), so Ctrl-Reset hands the monitor back. izapple2 implements the same
rule (`cardVidexVideotern.go:131-139`). POM2: `VidexVideotermCard::ownsScreen`
= TEXT && AN0.

- **AN0 moved into `Memory::DisplayState`** (it was a private `Memory::an0`
  with no reader). Written under `stateMutex` like the other fields, cleared
  by `resetSoftSwitches`, still carried in the snapshot trailer (the loader
  patches the published frame-start copies too). Being in `DisplayState`
  makes the display read it from the PUBLISHED per-frame snapshot like
  every other switch, folds it into `applyIdleSwitchOverride` (a paused
  machine poked from the debugger), and puts it in the static-text skip key,
  which compares the struct wholesale.
- **`Apple2Display::setCardVideoSource(CardVideoSource*)`** (was
  `setVidexCard`; renamed when the VidHD joined it) — non-owning, set by
  `MainWindow_SlotConfig.cpp`'s dispatch, cleared by the slot-rebuild
  pre-clear hook in `MainWindow.cpp` next to `setChatMauveCard(nullptr)`. In
  `render()`, right after the published state is known, `renderCardPicture`
  paints the card into `frameCard_` and publishes it (`useCardPicture_`;
  `width()/height()` return 720 × 216). Such a frame produces **no
  composite signal** (`signalProduced()` false), so every pipeline — OE GPU,
  OE CPU, AppleWin — presents the framebuffer, and the lit colour is
  `textLitColor(hiResMode)`, so the mono monitors tint the 80 columns like
  the Apple's 40. A card frame publishes **no static-text key**, so the next
  Apple frame always repaints; `setUseFrame80()` and
  `scheduleCpuDemodInto80()` (the doors every Apple frame goes through) clear
  `useCardPicture_`.
- The picture keeps the 4:3 on-screen box (the layout uses
  `Apple2Display::kWidth/kHeight`), like the 560-wide DHGR frame does; the
  texture is reallocated on the size change (`MainWindow_Screen.cpp`).
- **Why an interface, not a sibling `Apple2Display_Videx.cpp`**:
  `Apple2Display.cpp` is linked by ~50 hand-listed test and tool targets; a
  direct call into the card would have added the card and its CRTC to every
  one of those link lines. Through `CardVideoSource.h` the display links
  nothing new. The painter lives in the card, the switch rule too, and the
  publish step (`renderCardPicture`) is inline in `Apple2Display.h` — the
  `.cpp` is close to its `tools/file_size_budget.txt` ceiling.

**ROMs** (none tracked; RomFetch pulls all four — POM2's archive.org
`pom2_firm.zip` first, else RetroBIOS `bios/Arcade/MAME/a2vidtrm.zip` —
CRC + SHA-256 gated):

| `roms/` file | MAME member | CRC32 | Role |
|---|---|---|---|
| `videx_videoterm_v24_60hz.bin` | `6.ic6.bin` (2 KB, upper KB `$FF`) | 5776fa24 | firmware, BIOS 0 — preferred |
| `videx_videoterm_v24_50hz.bin` | `videx videoterm rom 2.4.bin` (1 KB) | bbe3bb28 | firmware, BIOS 1 — fallback |
| `videx_videoterm_char_normal.bin` | `videx videoterm character rom normal.bin` | 87f89f08 | normal set — required |
| `videx_videoterm_char_inverse.bin` | `4.ic4.bin` | 8a497a48 | alternate set — optional |

The two firmwares differ in four bytes, all in the 6845 init table at offset
`$A1` (R0 `$7B`/`$7A`, R4 `$1B`/`$22`, R5 `$08`/`$00`, R7 `$19`/`$1D`) — the
50 Hz one only changes the blink rate here. The picker offers the card only on
a ][ / ][+ (not on an `iieMode` profile: their 80 columns are built in) and
only with a firmware + the normal set present.

**Snapshot.** `"VDXT"` v1: magic, version, bank quarter, R0-R17, address
latch, 2 KB VRAM. Refused whole when foreign, short, of another version, or
carrying a bit a register's mask forbids.

Pinned: `videx_videoterm_bus`, `videx_videoterm_render`,
`videx_videoterm_snapshot` (synthetic ROM + font), `videx_videoterm_boot`
(ROM-gated, SKIP 77: `PR#3` on the real ][+ ROM → 6845 at 80 × 24 × 9,
AN0 set, `]` and `PRINT 6*7` → `42` in the card's VRAM, 720 × 216 published;
Ctrl-Reset → AN0 clear, 40 columns), plus the catalog sweeps
`card_snapshot_contract` and `slot_configuration_coordinator`.

**Not modelled.** The 6845's light pen and status register (interlace sync &
video IS modelled: R9 + 2 rasters per row, blink counted in fields — see the
table above); a raster-accurate CRTC (a mid-frame R12/R13 write shows next
frame); the Videoterm's optional soft-switch hardware beyond the TEXT+AN0
rule; the other character sets. The //e-era UltraTerm is its own card,
[§ Videx UltraTerm](#videx-ultraterm-videxultratermcard).

### VidHD (`VidHDCard`)

*(2026-10-16, DISPLAY-001)* Catalog key `vidhd`, label "VidHD (Super
Hi-Res)". Blue Shift's VidHD shows the Apple IIgs Super Hi-Res modes on a
//e; it adds no 65816 and no Toolbox, so this is a **display** extension and
nothing more. No MAME device exists: a port of AppleWin's partial model
(`source/VidHD.cpp`, the SHR scanner `updateScreenSHR` /
`getVideoScannerAddressSHR` in `source/NTSC.cpp` :905-912 + :1866-1895, the
`IOWrite_C02x` / `IOWrite_C03x` hooks in `source/Memory.cpp` :622-650), with
the line painter taken from pom2gs's VGC (`drawShrLine`, `rgb12`). No ROM.

**Bus.** Reads of `$Cn00/01/02` answer `$24 $EA $4C` (AppleWin `IORead`, bytes
from the card's firmware). `InitializeIO` registers this as `IOReadCx`,
not `IOReadC0` (`Memory.h` `RegisterIoHandler`, AppleWin `6c579da5bd94`).
Other slot-ROM bytes and every `$C0nX` read return the floating bus; no
`$C800` window is claimed. On a //e, slot 3 detection requires external
slot ROM selected (`$C00B`). The card's registers are
**not** in its slot: it latches the motherboard WRITES to `$C022`
SCREENCOLOR, `$C029` NEWVIDEO, `$C034` BORDERCOLOR and `$C035` SHADOW.
`Memory::softSwitchAccess` forwards exactly those four, write-only, through
`SlotBus::broadcastVideoSwitchWrite` → `onVideoSoftSwitchWrite` (the Chat
Mauve's channel), one test inside the existing `$C02x` and `$C03x` branches —
nothing on the RAM path (PERFORMANCE §§ 8.2/8.5). The motherboard's own
meaning survives: `$C02x` still toggles the cassette output (ROMBANK on a
//c), `$C03x` still clicks the speaker. No read-back (AppleWin: "VidHD has no
support for reading the IIgs video registers"). A bus reset clears NEWVIDEO.

**Picture.** SHR is on while NEWVIDEO bits 7 and 6 are both set (AppleWin
`IsSHR`), and then `ownsScreen()` holds whatever TEXT / MIXED / AN0 say. It
goes through the same `CardVideoSource` seam as the Videoterm (the display
holds one pointer; the resolver keeps the Videoterm off every //e and the
VidHD off everything else, so they never meet). 640 × 400: 200 SHR lines,
each painted on two rows. Memory is the //e's AUX RAM — a IIgs shadows bank
`$E1` from there: line *y* at `$2000 + 160·y`, its SCB at `$9D00 + y`, the
palette at `$9E00 + 32·(SCB & $0F)`, 16 little-endian `$0RGB` words, each
4-bit component × 17. SCB bit 7 = 640 mode: four 2-bit dots per byte, MSB
pair first, palette quarters 8, 12, 0, 4 (IIgs HW Ref table 4-21); else 320
mode, high nibble first, each dot doubled, and with SCB bit 5 (colour fill)
index 0 repeats the previous dot's colour. A fill line starts from MAME's
`fillmode_init[SCB & $1F]` (John Brooks's IIgs measurement: entry 2 for
palette 0, else entry *n* of palette *n*), assumed to hold on the VidHD too.
Painted whole each frame, not raster-raced.

**Which aux RAM.** The bank the CPU has selected — the one RAMWRT / 80STORE
writes, i.e. the RamWorks bank in use (AppleWin reads `memaux`, the active
bank). `Memory`'s `aux` array *is* that bank in place (a RamWorks switch
memcpys into it), so the pointer is stable: `Memory` installs it on its slot
bus (`SlotBus::setAuxRamRef`, beside the cycle-counter ref) and a plugged
card reads it through `SlotPeripheral::busAuxRam()`. No Memory dependency in
the card, nothing new on `Apple2Display.cpp`'s link lines. A standalone test
card takes `setAuxRamOverride`.

**Where.** Any slot 1-7 of a //e-class profile with slots.
`SlotConfigurationCoordinator::resolve` drops a saved `vidhd` on a ][ / ][+
(AppleWin mirrors the paging switches into a card-side aux RAM there; POM2
does not) and on the //c family (no slots), keeping the key the way it does
for the Videoterm on a //e; the picker greys it out and `--slot` refuses it.

**Snapshot.** `"VDHD"` v1: magic, version, the four registers. AppleWin also
saves its ][+ memory mode, which POM2 has no use for.

**Text colours** *(2026-10-21)*. SCREENCOLOR paints the Apple's own text
once a program moves it off the `$F0` the card comes up with: high nibble =
text, low nibble = background, in the IIgs's sixteen master colours (Apple
II Technical Note IIgs #63, Table 1, `VidHDCard::iigsColour`). Software
relies on it on a VidHD — the ProDOS text-colour themes in
a2stuff/prodos-drivers write `$C022`/`$C034` for "any Apple II equipped with
a VidHD card". `CardVideoSource::textColours` hands the pair to
Apple2Display, which remaps the text rows (`tintText`, shared with the Chat
Mauve) and keys the text-frame cache on it.

BORDERCOLOR (`$C034`, low nibble) is a band around the picture in the
screen window, as thick as a IIgs's border (KEGS: 32 of 640 columns, 16 of
200 lines a side): `CardVideoSource::borderColour`, latched by
`Apple2Display::render` under the lock (`cardBorderColour`), painted by
`MainWindow_Screen.cpp`. Black, the power-on value, is no band, so an
unthemed machine looks as before; the monitor artwork, a monochrome monitor
and the kiosk view show none.

**Not modelled.** SHADOW's meaning, B&W DHGR (NEWVIDEO bit 5: a IIgs feature,
TN IIgs #29, with no evidence the VidHD has it), the VidHD's own
extended text modes (80×45, 120×67, 240×135) and their colours, its
enable/disable switch, SHR raster effects (an SCB or palette change mid-frame
shows next frame), and the ][ / ][+ aux mirror. A mono monitor setting does
not tint the SHR picture. The picture keeps the 4:3 on-screen box like every
other frame.

Pinned: `vidhd_card` (detection bytes, the four registers off real bus
writes, reset, 320 / 320 + fill / 640 pixels written through `$C005`,
the RamWorks bank, the publish through `Apple2Display`, snapshot), plus the
catalog sweeps `card_snapshot_contract` and `slot_configuration_coordinator`.

### Static-text frame skip (`TextFrameKey`)

`render()` returns without painting when the frame is full-screen TEXT that is
byte-identical to the one already in the framebuffer. Measured **93.4 → 15.0
µs/frame (−84 %)** on booted DOS; worst case (text churning every frame) is a
wash. Key terms: `DisplayState` + `isIIE` + FLASH phase + OE `textSharp` + `hiResMode` + the
character ROM **by value** + `$0400-$0BFF` from main *and* aux **by value**
(the union of text/lo-res pages 1 and 2 — page routing is deliberately not
resolved, so no routing rule can be got wrong).

Three exclusions, all load-bearing:

| Excluded | Why |
|---|---|
| Beam-raced frames (`!events.empty()`) | Painted as bands with different `DisplayState`s + a column-bounded save/restore; corresponds to no single whole-frame state. Key invalidated. |
| Graphics / MIXED | Painters write phosphor persistence (`max(target, prev × decay)`), so output changes every frame from identical inputs. `renderText`/`renderText80` write none. |
| CPU demod (`cpuDemodGfx`) | AppleWin / OE-CPU overwrite `frame80` from the composite signal. Key invalidated. |

The key also carries the **Le Chat Mauve** card identity + its
`renderStateKey()` (variant, latch, the Eve's switch byte, invertBit7, the
RVB Graph register generation).
`Memory::DisplayState` is not sufficient: $C0B0-$C0BF are guest writes that
select the colour-TEXT renderer (and the 560-wide `frame80`), reach the card
via `SlotBus::broadcastVideoSwitch`, and push **no video event** — so
without them the skip served a stale screen at the wrong geometry on the //c
PAL profile's built-in slot 7. Fixed 2026-07-31; pinned by section 9 of
`display_dirty_skip`, which only bites when the card is actually **plugged into
the SlotBus** (handing it to the display alone makes the section vacuous).

PAL is automatic: FLASH derives from `frameCounter`, the *emulated* frame index
(`cycleCounter / (65 × scanlinesPerFrame)`), so 312-line/50 Hz and 262-line/60
Hz each advance the key at their own rate.

`invalidateTextFrameCache()` is public — any caller that mutates the framebuffer
behind `render()`'s back must call it. Pinned by `display_dirty_skip`, which
runs two machines in lockstep (one skipping, one forced-full) under both
standards and requires bit-identical output; its header records which key terms
are mutation-proven load-bearing and which are defensive.

### Colour burst per scanline (`ColourBurst`, `BurstMonitor`, `Apple2Display_Burst.cpp`)

The Apple decides, line by line, whether a colour burst goes out — and the
monitor decides what to do with it. POM2 models both, at render time, from the
beam-stamped soft-switch log (`Memory::takeVideoEvents`); the CPU path is not
touched. Three files, three concerns:

| File | Concern |
|---|---|
| `ColourBurst.h/.cpp` | the Apple: burst states 0-4 and CLRGATE' falls on every line of the frame |
| `BurstMonitor.h/.cpp` | the monitor: per visible line, `Normal` / `Killed` / `VInverted` |
| `Apple2Display_Burst.cpp` | what each colour pipeline paints for that answer |

**The gate.** [B] Sather, *Understanding the Apple IIe* Fig. 8.5 (p. 8-10):
`CLRGATE' = (TEXT'·HBL·H3·H2)'`, re-registered every scanner state by Q3
falling during PHASE 0; p. 8-16: COLOR BURST' is "a 14-cycle (four video
scanner states) inverted sample of the COLOR REFERENCE ... gated by CLRGATE'",
which "never drops low if TEXT is set". In POM2's hpos (state index from H =
$00: HBL 0-24, display from 25) that is **sync hpos 9-12, burst hpos 13-16**
(Table 3.2 p. 3-15 counts the same states from the first visible one: sync
CK 49-52, BURST CK 53-56). The gate is decided state by state, so a TEXT flip
inside the window leaves 0 to 4 burst states, and a TEXT period entirely in
HBL — a zero-width segment the beam replay drops — still removes the line's
burst (AppleWin GH#1443 models the same gate).

**The lag** (`kBurstTextLag = 1`). The stamp of a `$C050`/`$C051` event is the
bus cycle of the access (`Memory::accessCycle`, the 4th cycle of `BIT abs`).
[B] Sather p. 7-3 note 3 puts the IOU soft-switch window at PHASE 0 · RAS' ·
Q3, and p. 8-16 has CLRGATE' clocked out by Q3 falling during PHASE 0 — the
edge that closes that window: a register clocked by the edge that ends the
write cannot take the new level on it, so CLRGATE' shows it one state later.
[A] Real PAL //e + JVC TM-1010PN, photographs, 2026-11-28 (private test
program), bounding it on both sides: a TEXT period ending on hpos 11, 12 or 13
leaves the colours as they are, one ending on hpos 14 makes the killer act,
one ending on hpos 15 gives R-Y inverted. With lag 1 those are 4, 4, 3, 2 and
1 burst states; lag 0 would make hpos 14 a 3-state burst (colour), lag 2 would
make hpos 13 a 2-state one (killed). [F] on a board; settled by a scope on IOU
pin 37 (CLRGATE') against a `BIT $C050`.

**The R-Y reversal** (`kVSwitchTauStates = 1.2`). [B] Sather pp. 8-18..8-19:
the TCA650's switch (pin 16) "toggles when CLRGATE' falls" — at the START of the
burst — and its phase-alternated output (pin 15) "is coupled to pin 11, the
subcarrier input to the R-Y modulator". A carrier through a tuned coupling
reverses as v(t) = s(1 − 2e^(−t/τ)), τ = Q/(πf): the first ~τ·ln 2 of a burst
still carries the previous line's R-Y phase. Integrated over the burst
(`LineBurst::ident`, against the picture's phase): 4 states +0.42, 3 states
+0.20, **2 states +0.013, 1 state −0.089**. [F] τ (1.17 µs, Q ≈ 16) is fitted
to the two photographs; settled by a scope on TCA650 pin 11 across a CLRGATE'
fall, or the circuit values of Fig. 8.6.

**PAL //e.** [B] Sather pp. 8-16..8-19, Fig. 8.6: same horizontal timing; the
TCA650 makes the 4.43 MHz burst from CLRGATE' and its R-Y phase switch "toggles
when CLRGATE' falls" (`LineBurst::falls`). GR+2 drives /CLR of the LS175
colour-word latch (UA15): **no chroma leaves the Apple wherever the picture is
text** — the MIXED band (POM2's crisp band was already right) and, now, a TEXT
segment on a line that also shows graphics, cut column by column inside the OE
demod ([D] AccurApple @ 15ed7739 `composite_to_rgb.wgsl:455-466` cuts it per
character the same way).

**NTSC.** No latch: [B] p. 8-16 "Coloring of TEXT characters does occur in
MIXED GRAPHICS mode because the COLOR BURST is not turned off" (and
*Understanding the Apple II* p. 8-5 for the ][, "the four lines of text at the
bottom of the screen are still green and violet"). With **Sharp text off**, the
signal pipelines (OE GPU/CPU, AppleWin) now demodulate the MIXED band — its
text dots go into `signalBuf` (`mixedBand` in `fillCompositeSignal`) instead of
a crisp patch; with Sharp text on (the default) the band stays crisp, the same
readability choice as full-screen text. The LUT/MAME pipelines draw text crisp,
as MAME does. Full-screen TEXT with Sharp text off is now luminance only on both
standards: no burst, no colour (it used to demodulate coloured fringes).

**][ / ][+ and //c.** [B] *Understanding the Apple II* pp. 8-5, 8-11:
Revision 0 always sent the burst; Revision 1 added the Q6 killer (TEXT kills
it); Revision 7 moved the window from HBL·H4·H2' (hpos 17-20, after an
eight-state sync) to HBL·H3·H2 (hpos 13-16); Revision 8/9 gates it in LSTTL.
`BurstRules` carries the three (`kBurstIIe`, `kBurstIIPreRev7`,
`kBurstIIRev0`); the profile switch picks pre-Revision-7 for the "Apple ][
(1977)" and the //e rule for the ][+, the //e, the //c, the //c+ and the PAL
profiles (`Apple2Display::setBurstBoard`). [F] a profile names a model, not a
board; the ][ lag is the //e's unmeasured; the //c is assumed to share the
//e's IOU logic — settled by a board-revision setting, a scope on a ][, and the
//c Technical Reference's video timing. The SDK and the headless runner keep
the //e rule.

**The monitors** (`BurstMonitor.h`, every constant graded there). Both are
modelled in steady state — the model runs over the frame three times before it
answers, so a repeated effect is exact and a re-rendered frame byte-identical;
the transient of a mode change is not modelled [F].

- **NTSC** — [D] GSSquared @ e569985e `AppleColorKiller.hpp:21-77`, fitted by
  its author to photos of an NTSC //e on an AppleColor monitor: the gate sees
  hpos 15-16 only, +4 per gated state, −5 per line with none, on > 96, off
  < 60, cap 716. Pinned: after 100 full lines colour holds 131 more (its
  issue #217); an isolated burst-less line keeps colour. [D] AppleWin @
  0aee064a (window h12-15, `NTSC.cpp:98-99, 581-584, 2071-2090`) and MAME @
  20859be2 (no burst model) differ.
- **PAL** — a TDA3560-class decoder, run line by line (`PalDecoder`). [B]
  Philips data book 1986, TDA3560: the burst is keyed by the sandcastle "just
  after the sync pulse", ~4 µs (the Apple's whole window); identification is a
  synchronous H/2 detector on a 330 nF capacitor; "when the colour killer is
  active, the saturation control voltage is reduced to a low level ... Colour
  switch-on can be delayed by proper choice of the time constant for the
  saturation control setting circuit", saturation being linear over a 2-4 V
  control range; the A.C.C. is "synchronous detection ... followed by a peak
  detector" (a short burst keeps its peak, so the gain stays 1); the PAL
  switch is a bistable stepped every line and set by the identification; the
  delay line averages each line with the one before. Per line: the decoder's
  switch steps, the Apple's steps once per CLRGATE' fall (an even count leaves
  them one apart); the detector reads `ident` against that relative phase into
  a one-pole integrator; below −kFlip the bistable is corrected; the killer
  acts below kOff and releases above kOn; killing drops the saturation voltage
  at once, releasing lets it climb back over `kSatRampLines`, and chroma only
  shows above `kSatThreshold` of the way; R-Y comes out as (relative +
  previous line's)/2. Codes: `Normal`, `Killed`, `VInverted`, `VCancelled`
  (B-Y only), `Reduced` (colour coming back); the numbers (`LineColour`: gain,
  R-Y factor) go to the pipelines.

  The monitor is a **JVC TM-1010PN** (identified 2026-11-28); its service
  manual was not found (manualslib lists only its operating instructions), so
  its decoder IC and RC values are unknown and the constants are fitted [F] to
  all the photographs at once ([A] real PAL //e + JVC TM-1010PN, photographs,
  2026-11-28, private test program; per-line profiles measured on them):
  - 2-state bursts on every line: killer; 1-state: R-Y negated; 3-4 states and
    TEXT ending on hpos 11-13: normal colour.
  - The killer is **per line** (AccurApple's 312-line window does not apply to
    this monitor): after a run of 2-state lines, full bursts bring colour back
    **7 ± 1 lines** later — a flat grey band, then a ~2.5-line rise (measured on
    the photo: dot texture ends at line 151.3, chroma half-rise at 158.3; 1.85
    photo pixels per line, ±1 pixel on each edge).
  - After a run of 1-state lines, the negated colour holds ~3 lines, then ~12
    lines of grey, then normal colour (two photos: 44.3 / 56.2 after a run
    ending on line 40; 119.4 / 131.4 after one ending on 116).
  - Fitted (grid search over all cases): integrator 9 lines, flip 0.06, on
    0.03, off 0.02, saturation ramp 12 lines with a 0.75 threshold. Residuals:
    the 2-state recovery comes **+3.7 lines late** (162 vs 158.3), the 1-state
    one **~2 lines early** (42 / 54 vs 44.3 / 56.2; 118 / 130 vs 119.4 /
    131.4). One integrator cannot make the second band (flip + recovery) as
    much longer than the first as the photos show; an asymmetric detector
    (charge vs discharge) would, but nothing in the data book supports a
    choice [F].
  - Consequence: an isolated burst-less line now costs ~20 lines (the missed
    V step found, the killer acting, colour coming back) — a prediction, not
    yet photographed [F].
  AppleWin @ 0aee064a kills colour at once on 50 Hz.

**AppleWin GH#1443 — Crazy Cycles part II on a PAL //e** (French Touch's public
demo, DIX's `CC_2015`). The issue's evidence, graded:
- [A, reported] tomcw, Enhanced //e on a Mitsubishi PAL TV (photographs in the
  issue): HGR Homer on the left with TEXT thrown on the right → the whole
  screen is black and white; TEXT on the left, HGR Homer on the right → colour.
  wiz21b's video of a real PAL CRT beside AccurApple shows the same. A TV, not
  the JVC monitor the decoder constants are fitted to — the answer only has to
  agree in kind.
- [D] tomcw's trace (AppleWin): the TEXT-left half throws TEXT at hpos 23 and
  graphics back at hpos ~51-54. POM2's own log of the frame agrees: TEXT-left
  throws `$C051` at hpos 23 and `$C050` at hpos 29-57; HGR-left throws `$C050`
  at hpos 21-23 and `$C051` at hpos 29-57, so TEXT stays on through the next
  line's burst window.
- [D] AppleWin's fix (bc7c6b2150, 9fb8bdef30 @ AppleWin master): its PAL
  colour TV no longer kills colour the instant TEXT is set — "TV's can take
  many lines" — the colour is decided from the burst window, as here.
- [E] MJ Mahon, quoted in AppleWin GH#763: analogue sets "take many lines of no
  burst to switch between colour and monochrome", the oscillator flywheeling
  through missing bursts — the shape of the per-line decoder above.
- [A, reported] fenarinarsa in GH#763: a real PAL machine shows MIXED text
  white — the LS175 cut (§ above).
POM2 gives both halves for the right reason, with nothing added: HGR-left lines
carry TEXT through hpos 13-16, so no line has a burst and the PAL decoder kills
the colour (the Homer half striped grey, the Apple's trap being out too, as
TEXT stood at sync); TEXT-left lines have TEXT off in the window, full burst,
colour. Pinned in the corpus (`dix-auto` checks `crazy-cycles-hgr-left` /
`crazy-cycles-hgr-right`, blessed 2026-11-29 after checking both pictures).

**The pipelines.** `computeBurstResponse` runs in `render()` after the card
check; `finishBurstFrame` at its end.

| Pipeline | `Killed` | `VInverted` / `VCancelled` | PAL text cut |
|---|---|---|---|
| LUT/MAME (`ColorNTSC`, `CompMedium`, `Comp4Bit`) | the 1-bit dot stream where the dot pattern reaches the monitor (NTSC; PAL with the Apple's trap out), the colour's luminance elsewhere (frame moved to 560) | per pixel in Y'UV: B-Y × gain, R-Y × gain × factor | text is crisp already |
| OE CPU (`Apple2Display_OeDemod.cpp`) | chroma gain 0 (luminance FIR; no 3.56 notch where the Apple's trap is out) | gain and R-Y factor per row, or the per-line factor through the delay line | chroma taps of text columns dropped |
| OE GPU | the frame goes to the CPU twin (as a non-uniform phase does) — parity kept without a shader change | same | same |
| AppleWin | dot stream, as LUT | per pixel, as LUT | text columns from the dot stream |
| Mono, Le Chat Mauve RGB | untouched: no burst on those wires | | |

**Cost.** `computeBurstResponse` scans the events for a TEXT edge; with none and
TEXT off — nearly every frame — it returns before anything else. Pinned by
`colour_burst` (the record and the two monitors on synthetic edges) and
`colour_burst_pipelines` (a beam-raced 6502 loop of the test's own, PAL and
NTSC, through every pipeline; the 1-cycle calibration case; NTSC MIXED colour;
mono untouched; OE GPU routed and pixel-identical to OE CPU).

**The PAL luminance trap.** [B] Sather Fig. 8.6 and p. 8-19: "a gated trap
which removes 3.56 MHz variations from the LUMINANCE signal during GRAPHICS
time" — L7/C111 grounded by Q3, driven by the second half of UC15 (LS74):
D = GR (GR+2), clock = SYNC, cleared by the COLOUR/MONO switch. So the trap
follows GR+2 as it stood at the line's sync, for the whole line
(`LineBurst::trap`): a line whose sync saw text keeps the dot pattern in its
luminance, in colour or not. [A] the photographs agree: the texture shows on
every line the TEXT period touched at sync — in grey under the killer, inside
the colours where the killer does not act (TEXT ending on hpos 11-13: the same
hues, paler and striped; luma steps in the colour areas 24.7 / 25.1 against
15.1 on the untouched picture at the same scale) — and the grey band that
follows a run is FLAT: the Apple's trap is back there while the monitor still
kills. The OE demod uses a 1-2-1 luminance kernel instead of `lumaK` (whose fs/4
notch stands for the trap in this pipeline) on those lines — [F] the monitor's
luminance response; the LUT/MAME and AppleWin pipelines show a killed line's
dot stream there and the colour's luminance elsewhere. [F] which SYNC edge
clocks UC15 (hpos 9 taken).

**The OE "PAL composite" knob is the delay line** (2026-11-28): each line's
U/V averaged with the line before's (blanking above line 0), in the CPU demod
(`Apple2Display_OeDemod.cpp`, which takes the burst model's per-line R-Y
factor before averaging) and in the GLSL (two rows sampled), pinned by
`oe_demod_gpu_cpu_parity`. It used to flip V on odd rows of a signal that
never alternated; the SDK forces it on for PAL timing (`Pom2Core.cpp`
`setDisplayMode`), which is now the right default for a PAL monitor.

### Composite NTSC shader (`ColorCompositeOE`)

OpenEmulator-inspired GPU pass: instead of decoding to RGB on the
CPU, `Apple2Display::fillCompositeSignal()` serialises the active
video mode (HGR / DHGR / 40-col text / 80-col text / 40-col lo-res /
DLGR double lo-res)
into a 1-bit 14.318 MHz luminance waveform — 560 samples × 192
lines, one byte per sample (`signalBuf`). HGR reuses the existing
`buildBitStream()` so the per-byte half-dot delay is preserved.
Lo-res emits `(nibble >> (absX & 3)) & 1` at every sample; DLGR
interleaves the raw aux nibble at `absX & 3` and the main nibble at
`(absX+1) & 3` like `renderLoResDouble` (MAME's word builder — see § DLGR).
The shader's NTSC demodulator recovers the 16 colours from the same
spectral mechanism a real CRT uses (no palette lookup).

GPU demod phase must match `renderCompositeOeCpu()` — see
`docs/archive/oe_gpu_cpu_parity.md` (historical) and the
`oe_demod_gpu_cpu_parity` test.

`MainWindow::drawScreenImage()` uploads `signalBuf` to an `R8` GL
texture and runs `NtscPostProcessor::process()`. The fragment shader
(`NtscPostProcessor.cpp` `kFragmentShader`):

1. Optional barrel distortion of UVs.
2. For each output fragment, 17-tap accumulation of signal taps through
   **OpenEmulator-exact FIR kernels** — a Dolph-Chebyshev(50 dB) window ×
   sinc lowpass, reproduced with libemulation's own realIDFT recipe
   (`OEVector::chebyshevWindow`/`lanczosWindow` + `OpenGLCanvas.cpp`) at
   the *AppleColor Composite Monitor IIe* config (luma 2.0 MHz, chroma
   0.6 MHz, Y'UV). Hard-coded as 9 symmetric coeffs each:
   - **`lumaK`** (sum 1) **notches fs/4** (`|H(0.25)|` ≈ 0.002, −3 dB ≈
     1.64 MHz), killing the dot-crawl the old gaussian (sigmaY 0.8,
     `|H(0.25)|` ≈ 0.46) produced.
   - **Chroma** (sum 2 = the ×2 demod gain): the **Sharpness** knob blends
     the OE-faithful soft kernel (0.6 MHz) ↔ a sharp 2.0 MHz kernel. At
     **Sharpness 0.5** (default) the GPU uses the soft kernel only — same
     as the CPU path and OE-faithful demod (avoids hue-ringed edges at
     transitions while solid fills stay correct).
   The CPU path (`Apple2Display::renderCompositeOeCpu`) mirrors `lumaK`
   and the same soft↔sharp chroma blend — MainWindow feeds the live
   hue / Sharpness / PAL / textSharp knobs to the display every frame via
   `Apple2Display::setOeDemodParams` (2026-07: they used to be GPU-only,
   leaving the sliders silently dead in OE-CPU mode and popping off on
   OE-GPU mixed frames, whose graphics band demodulates on the CPU).
3. Chroma is recovered by multiplying each tap with
   `sin(π/2 · (x + phaseOffset))` and `cos(π/2 · (x + phaseOffset))` —
   Apple II's 4× subcarrier alignment. **`phaseOffset = 1` in DHGR**
   (HGR/text = 0) so OE GPU/CPU and ColorAppleWin match MAME
   `rotl4b(lutEntry, absX+1)`.
4. YIQ → RGB via the standard NTSC matrix, then **hue** rotates the
   IQ vector, **brightness**/**contrast**/**saturation** apply
   in RGB space.
5. **Persistence** is a `max(decoded, prev * decay)` blend with the
   previous output frame held in a ping-pong FBO.
6. **Scanlines** darken odd output rows (output texture is 2× the
   signal height); the leftover **barrel** factor curls UVs at the
   edges.
7. Optional **shadow mask** post-effect: procedural RGB-stripe mask
   (`Triad` / `ApertureGrille` / `Dot`) multiplied into the pixel
   after demodulation. No texture upload — driven by `mod(outX, 3)`
   so the cost is one branch + one vec3 multiply per pixel. `Dot`
   alternates triplet phase every other row for the quincunx look.
8. Optional **PAL composite** mode: the PAL decoder's delay line — each
   line's U/V averaged with the previous line's (the cancellation of hue
   errors at the cost of vertical chroma resolution). It flipped the V sign
   on odd scanlines until 2026-11-28 (§ Colour burst per scanline). NTSC
   mode by default.

**Sharp-text bypass.** TEXT under composite is faithful to a real
CRT but blurry — fine for nostalgia, awkward for everyday use. The
`textSharp` knob makes `MainWindow::drawScreenImage()` skip the
shader for the whole text screen and draw the crisp RGB framebuffer
instead. Toggled live in the CRT Settings panel; on by default.

`OpenGLShader.cpp` provides the small `compileShaderProgram()` helper
+ a lazy `glfwGetProcAddress` table on Linux/Windows (macOS gets
GL 3.x from `<OpenGL/gl3.h>`, Emscripten from `<GLES3/gl3.h>`). The
shader source is single-pass, gated on `#version 150` (desktop) /
`#version 300 es` (WebGL2). No OpenEmulator / libemulation code is
copied — the implementation is rewritten from the public NTSC spec
(FCC/CCIR §73.682) and the openemulator-explainer notebook by
Zellyn Hunter (algorithm description only).

The knobs are stored **per monitor** since 2026-11-05 — see
[§ CRT settings per monitor](#crt-settings-per-monitor-crtpresetsh). Two
flags describe the machine rather than a look and stay global: `ntsc_pal` and
`ntsc_text_sharp`. The CRT Settings panel (View → CRT Settings) drives them
live.

If shader compilation fails (driver too old, GLES2-only context,
…), `NtscPostProcessor::available()` returns false and POM2 silently
falls back to the regular `ColorNTSC` LUT framebuffer for the mode —
the menu entry stays usable but the result is indistinguishable
from `ColorNTSC` until the GL state catches up.

> **Note:** since the Phase-4 split, `NtscPostProcessor` is **demod-only**
> (steps 2–4, 8 above). The CRT *glass* — barrel geometry (step 1),
> persistence (5), scanlines (6) and shadow mask (7) — moved to the shared
> `CrtEffectStack` (below), so OE chains into it like every other mode.

### Universal CRT effect stack (`CrtEffectStack`)

`src/CrtEffectStack.{h,cpp}` applies the CRT glass on top of *any* RGBA
framebuffer (MAME LUT, Chat Mauve, mono, AppleWin) — gated by "CRT effects
on all modes" — and is the single effect implementation OE also chains into.
Effect order in the fragment shader: barrel → hue → BCS → phosphor curve →
scanlines → shadow mask → center-lighting (vignette) → luminance gain →
edge-mask → persistence (ping-pong FBO, applied last so the afterglow isn't
re-attenuated by the glass each frame). The scanline→mask→lighting→
luminanceGain ordering matches OpenEmulator's display shader
(`OpenGLCanvas.cpp:117-126`).

#### CRT settings per monitor (`CrtPresets.h`)

Until 2026-11-05 one set of `ntsc_*` values served every display mode, so
tuning the green monochrome tube detuned the composite colour set. The panel
had also once carried "look presets" and lost them, because one click
overwrote the whole block. Both have the same answer, **layers**:

    value = the user's override for (this monitor, this field), if any
          ; else the monitor's built-in preset.

`CrtPresets.h` is the policy — pure, no GL, no settings file, tested by
`crt_presets`. A *monitor* is one `Apple2Display::HiResMode`; a *field* is one
of the seventeen glass knobs. Overrides are sparse: moving the scanlines on
the amber monitor stores `crt_amber_scanlines` and nothing else, anywhere. A
field put back to its preset (right-click on the control) leaves **no key**,
so a preset that improves in a later release reaches every field the user
never touched. An override equal to today's preset is still an override — it
is the user's choice and survives a change of the preset.

- **Keys**: `crt_<monitor>_<field>`, monitors `ntsc`, `medium`, `4bit`,
  `chatmauve`, `oe`, `oecpu`, `white`, `green`, `amber`, `applewin`. They are
  built at run time, so `tools/check_settings_keys.sh` does not see them; the
  flag `crt_per_monitor` is the literal it does see.
- **The presets are grade F.** Every monitor is POM2's long-standing default;
  the three monochrome ones add a glow (0.30 green and amber, 0.20 white). No
  photograph and no measurement stands behind those numbers. Settled by:
  photographs of each monitor at a known exposure. Casso's own preset values
  were not taken — they are tuned for a different shader chain.
- **Carry-over**, once (`MainWindow::loadCrtSettings`, flag `crt_per_monitor`):
  each legacy `ntsc_*` value that differs from the default becomes an override
  on **every** monitor — the picture the user tuned is the picture they get —
  and the legacy key is erased. A value still at its default becomes nothing.
  An upgrading user therefore sees one change they did not ask for: the glow
  on the monochrome monitors.
- **One invariant**: the parameters the processors run on
  (`ntscFx->getParams()`) are always `Overrides::resolve(current monitor)`.
  Nothing writes a look into them directly, or the next change of display mode
  would lose it. `MainWindow::syncCrtMonitor` runs at the top of
  `drawScreenImage`, so the look follows the mode whoever changed it (menu,
  palette, CLI, AI control server).
- The browser's cap on the barrel (0.03) is applied to what is *shown*, never
  to what is stored.

**GL teardown and FBO limits** *(2026-09-07)*. `~CrtEffectStack` was
`= default` and deleted nothing, opting the class out of its own teardown
contract; it calls `destroyGL()` now (`CrtEffectStack.cpp`). Both this
pass and `NtscPostProcessor` also resized their FBOs without clamping to
`GL_MAX_TEXTURE_SIZE` or re-checking completeness afterwards, so a 5K dock on a
4096-px driver (a Pi/V3D, typically) painted garbage in **silence** — the
allocation simply failed and the shader sampled nothing. Both now clamp
(`GL_MAX_TEXTURE_SIZE`, `CrtEffectStack.cpp`) and re-check
`glCheckFramebufferStatus(...) == GL_FRAMEBUFFER_COMPLETE`, logging the limit
they hit. The bandwidth-FBO failure path leaked its program (`bwProgram = 0`
without a delete), and `GL_UNPACK_ALIGNMENT` was left at 1 for ImGui — both
fixed.

**Glass details (2026-05 parity pass).**
- **Hue** is applied here (RGB→YUV BT.601, rotate U/V by `hue·π`, YUV→RGB) so
  the knob works on every mode, not just OE. The OE demod already rotates hue,
  so MainWindow passes `hue = 0` to the stack on the OE path (no double spin).
- **Shadow mask** uses the Lottes dark/light triplet (off-channels → 0.5, lit
  channel → 1.5) so the triad preserves average luminance, instead of the old
  pure-primary `(1,0,0)` mask that crushed 2/3 channels and over-darkened.
- **Mask pitch is glass, not signal** (2026-09-04). The mask's horizontal
  coordinate is pinned to a constant `kMaskUnitsX = 1120.0` (the 560-dot line
  at 2 units/dot), *not* derived from `uSrcSize.x`. It used to be, and since
  the triad period is a fixed 3 units that put half as many triads on screen in
  the 280-wide modes (legacy `frame`: 40-col text, 40-col HGR, lo-res) as in
  the 560-wide ones (`frame80`: 80-col, DHGR, Chat Mauve, OE demod) — flipping
  video mode changed the tube. A real CRT's triad pitch is fixed in millimetres
  whatever resolution it is fed. The vertical axis deliberately keeps
  `uSrcSize.y * 2.0`: the scanline count **is** a signal property (192 real
  beam sweeps), the mask is not. 560 was chosen as the reference over 280 so
  every 560-wide mode — including both OE paths — stays pixel-identical.
  Checked by `crt_barrel_view` (exit 3 on mismatch) — a ctest since
  2026-09-17, which skips without a GL context and RUNS in the CI
  `gl-software` job (Xvfb + Mesa llvmpipe).
- **Phosphor curve** (`phosphorGamma`, default 1.0 = identity) is a
  per-channel power law `rgb = rgb^γ` on the beam intensity → emitted light,
  applied after BCS and before the spatial scanline/mask modulation (which
  attenuates the light the phosphor already produced). It is the *luminance*
  half of the CRT phosphor model; `persistence` is the *temporal* half. γ > 1
  deepens shadows for more CRT-like contrast, γ < 1 lifts them. Default
  identity keeps every existing golden/parity test untouched. Slider range
  0.6–2.6, persisted per monitor as `crt_<monitor>_phosphor_gamma` (the old
  global `ntsc_phosphor_gamma` is migrated once).
- **Glow** (`bloom`, default 0 = off; `bloomRadius`, `bloomThreshold`) is a
  second **pre-pass** at source resolution *(2026-11-05)*: the bright part of
  the picture — above a threshold, through a quadratic knee that starts at
  half of it, because a hard cut bands as content crosses it — is blurred by
  a separable 9-tap Gaussian and added back in the glass shader after the
  shadow mask, so the halo is scattered light and is not re-cut by the mask.
  One program run twice: the bright-pass is folded into the horizontal leg's
  taps, so no pass is spent on the threshold alone. The radius is in 560-dot
  columns per tap, and the vertical step is scaled by the output aspect, so
  the halo is round on the screen whatever the source grid (280 or 560 wide)
  and whatever the window. At 0 the two passes are skipped and the glass
  shader's `uBloom` multiplies nothing — the picture is bit-identical to the
  feature being absent. [D] the shape is libretro's public-domain bloom, the
  knee and the folding Casso's; the weights are row 12 of Pascal's triangle.
  Pinned by `crt_glass_resample` case 4: lit beside a white block and falling
  to nothing, round, nothing under the knee, little inside it, identical at 0.
- **Analog RGB bandwidth** (`rgbBandwidthMHz`, default 0 = off) is a separate
  **pre-pass** at source resolution, ahead of the glass: a 17-tap Hann-windowed
  sinc low-pass, horizontal, per channel, run on the framebuffer's own sample
  grid. It models the video chain between machine and tube the way OpenEmulator
  models its *connection* types. The motivating case is Le Chat Mauve, which
  has two connectors (`docs/chatmauve_plan.md` § 3.7): a TTL RGB header (square
  dots — leave the knob at 0) and an analog Péritel socket where R/G/B each
  leave through a resistor ladder and a trim pot, then a cable (~5-6 MHz).
  - **Why the source grid, not the screen.** Band-limiting is an operation on
    the samples. A 560-wide `frame80` is clocked at 14.318 MHz, a 280-wide
    `frame` at 7.16 MHz, so one MHz figure is a different fraction of Nyquist
    per mode — which is exactly how one cable behaves, and is why there is no
    per-mode knob. Measured on the 560 grid (peak-to-peak out of 215):

    | cutoff | 7.16 MHz content (true 560-dot DHGR / COL280) | 3.58 MHz content (280-dot HGR doubled into `frame80`) |
    |---|---|---|
    | 3 MHz | 1 | 37 |
    | 4 MHz | 1 | 161 |
    | 5 MHz | 1 | 215 |
    | 7 MHz | 173 | 215 |

    So ~5 MHz softens a genuine 560-dot picture and leaves HGR alone; go to
    3-4 MHz to soften HGR too. On the 280-wide buffer a 5 MHz cutoff is above
    Nyquist (3.58 MHz), `applyBandwidth` returns 0 and the pass is **skipped**
    outright — a no-op that costs nothing, not a transparent filter.
  - Weights are normalised by their own sum, so DC gain is exactly 1: a flat
    field keeps its level whatever the cutoff and however the window truncates
    the kernel (checked — mean 180 → 180, span 0). Dragging the slider must
    not walk the brightness.
  - It is a windowed-sinc brickwall, not the 1st-order RC rolloff a real cable
    has. Deliberate: a knob that reaches "visibly soft" inside its range is
    more useful than a physically-shaped one that barely does anything, and the
    transition band of a 17-tap Hann is gentle enough to read as analog.
  - Graceful degradation, twice: a failed compile or an incomplete FBO zeroes
    `bwProgram` and logs, leaving the glass pass fully working with the knob
    inert — the pre-pass must never be able to take the CRT stack down.
- **Luminance gain** (`luminanceGain`, default 1.0) re-brightens post-mask,
  mirroring OpenEmulator's stage — pairs with scanlines/mask to recover
  brightness.
- **Center lighting / vignette** (`centerLighting`, default 1.0 = flat, OE's
  Apple II default): `lighting = cuv·(1/cl − 1); rgb *= exp(−dot(lighting))`,
  verbatim OpenEmulator. Lower values darken the edges.
- **Persistence** carries a `−0.5/256` noise floor (OpenEmulator) so faint
  trails decay fully to black instead of lingering at the quantization step;
  the slider stays a per-frame retention factor (POM2's documented model,
  not OE's seconds time-constant).
- **Not ported (intentional):** OpenEmulator and POM2 both run the glass in
  gamma space, so crt-lottes-style linear-light is a *beyond-OE* option, not a
  parity gap — left out.
- **Defaults are deliberately punchier than OpenEmulator** (`scanlines 0.25`,
  `shadowMaskStrength 0.5`, `persistence 0.4` vs OE's ~0.05/0.05/0). This is an
  intentional product choice (a visible CRT look out of the box), not an
  oversight; the dark/light mask keeps strength 0.5 tasteful. OE-faithful 0.05
  values remain available via the sliders.

**Anti-moiré (2026-05).** Barrel distortion warps the UVs non-linearly; the
scanline (period = 2 source-rows) and shadow-mask (period = 3 units) patterns
are high-frequency, so where the warp compresses the picture they exceed the
output Nyquist and alias into moiré "lines". Two-part fix:

- `MainWindow::drawScreenImage()` computes the on-screen target size **up
  front** and passes it to `CrtEffectStack::process(src, srcW, srcH, dstW,
  dstH)`, which renders the pass at **native output resolution** (decoupled
  from the source dims, which now only drive the *scanline* frequency via
  `uSrcSize.y`; the mask frequency is the fixed `kMaskUnitsX` above). ImGui then blits the result 1:1 — no second resample beat.
- The shader **analytically anti-aliases** the patterns: `fwidth()` of the
  scanline/mask coordinate measures how many pattern-units one output pixel
  spans; as that approaches Nyquist (which is exactly where the warp
  compresses) the modulation fades smoothly to neutral instead of moiréing.
  Scanlines also use a smooth `cos` beam rather than a hard `fract` edge, and
  the curved barrel border is a soft `fwidth`-based edge mask (no jaggies).

Inspect via `tests/crt_barrel_view` (a ctest since 2026-09-17): renders a
barrel + scanline + mask test (optional PPM source) to
`<probe dir>/crt_barrel_{on,off}.ppm` (`$POM2_PROBE_OUT`, else
`$TMPDIR/pom2_probes`), and fails on the two properties it can measure — mask
pitch (exit 3) and the RGB bandwidth pre-pass (exit 4). The images themselves
carry no hash: the GL path is FP/driver-dependent, so they are eyeballed.

**Glass-pass rules** *(2026-09-09, bug hunt #13 — the first hunt to drive
the real GL stage offscreen)*. (1) `sampleSrc` low-passes on horizontal
*minification*: a 560-wide frame — DHGR, 80-col, Le Chat Mauve, the OE
demod output — is minified whenever the screen widget is narrower than 560
physical pixels while the vertical axis still magnifies, so the pass
box-averages eight taps across the covered source footprint when
`outW/srcW < 0.995`; horizontal only (`dstH >= 192` in every aspect mode),
free on every magnifying path, `crt_barrel_view` byte-identical. (2) On a
`firstFrame` — every output resize, i.e. every frame of a window drag — the
ping-pong history is undefined, so persistence is 0 on exactly that frame.
Otherwise the retention per pass is `persistence ^ (dt · refreshHz)`
(`crtRetention`): the knob is what one 50/60 Hz machine frame keeps, the pass
runs per host present. All three pinned by `crt_glass_resample` (a real GL 3.2 context, exit 77 where
none can be made; CI's `gl-software` job runs it on Xvfb + Mesa llvmpipe). (3) The voxel grid is sized from
its tap — under OE-GPU the demod output, always 560 wide — not from the
framebuffer; `MainWindow_Screen.cpp` carries the tap's own size. No pin:
that file links into POM2 alone. History: CHANGELOG 2026-09-09.

### AppleWin NTSC (`ColorAppleWin`)

**Faithful port** of AppleWin's CPU-side NTSC composite simulation
(`source/NTSC.cpp::initChromaPhaseTables`, by Sheldon Simms / Tom
Charlesworth / Michael Pohoreski — GPL v2+). This display mode *is*
AppleWin's filter by definition, so for this mode only, AppleWin's code is
the reference for the algorithm (a [D] source — faithfulness to AppleWin,
not evidence about what a real monitor shows): the IIR filter coefficients
(`NTSC.cpp:115-132`), YIQ→RGB matrix and white/black/grey special-casing
are ported line-for-line and cited inline in `src/AppleWinNtsc.cpp`.

Consumes the same 14.318 MHz luminance bitstream `fillCompositeSignal`
generates for `ColorCompositeOE`. Decoding happens through static
`[4][4096]` phase tables built once at first use by
`AppleWinNtsc::ensureInitialized()`:

- For each (colour phase 0..3, 12-bit signal history): walk the 12 bits
  *oldest first*, **2× oversampled** (`phi += 45°` per half-step, 90°
  per dot — Apple II's 4× subcarrier alignment), through three cascaded
  2-pole IIR filters: `initFilterSignal` (input low-pass),
  `initFilterChroma` (band-pass @ fs/4 — the inverted-`x[0]` zero is what
  actually isolates chroma), `initFilterLuma0/1` (luma low-pass).
- Quadrature-demodulate chroma (cos→I, sin→Q, single-pole `/8`
  smoothing), then YIQ→RGB (FCC matrix). `y0` → Monitor table; `y1`
  (luma of *signal − chroma*, a comb) → Color-TV table.
- Runtime is a pure causal 12-bit shift register + one LUT lookup per
  dot (`NTSC.cpp:331`), no window-centring.

> **Why the rewrite (2026-05):** the prior gaussian-moving-average
> approximation computed luma with a window too narrow to notch the
> subcarrier, so luma absorbed the subcarrier and `signal − luma`
> cancelled chroma inside steady colour fills — the "almost no colour"
> bug (only edge fringes survived). The dedicated band-pass fixes it.

Three sub-modes via `Apple2Display::AppleWinSubMode`:

- **Monitor** — `g_hueMonitor` (luma y0). Sharp, full composite artifacts.
- **TV** — `g_hueColorTV` (comb luma y1) + a **3/4 + 1/4** blend with the
  previous Apple scanline **of this frame** — no history, and no
  `appleWinPrev80` (that buffer no longer exists): `AppleWinNtsc.cpp`'s
  `(3u*c + p + 2) >> 2` over `renderFrame`'s in-frame `prev` vector. The code
  is the faithful one: AppleWin's `updateFramebufferTVDoubleScanline` writes
  the unblended colour to the Apple line and 50/50 with the previous Apple
  line to the one between, whose mean is exactly 3/4 + 1/4. It models the
  comb-filter blur of a consumer TV, not phosphor persistence (that is the
  CRT stack's own `persistence`).
- **Idealized** — POM2-only (no AppleWin equivalent): Monitor luma with
  chroma boost ×1.6 for a punchy flat-panel look.

`CYCLESTART = 45°` aligns hues to the MAME reference out of the box (no
extra phase calibration); `rebuildForPhase()` adds an offset for the
render tool's sweep.

Pinned by `applewin_ntsc_smoke` (idempotent init, all-black/all-white
sanity, $7F neutral luma, **$2A solid-fill saturation guard** — the
regression test for the no-colour bug, Idealized artifact non-black, Tv
convergence, multi-line wrapping).

Full mode-by-mode comparison vs MAME / OpenEmulator / hardware lives
in [`docs/graphics_modes_comparison.md`](docs/graphics_modes_comparison.md).

### Test framework gotcha

Tests inherit parent's `-O3 -DNDEBUG` → would strip `assert()`.
`tests/CMakeLists.txt` adds `-UNDEBUG`.

### Parser fuzz smokes — `fuzz_disk_image`, `fuzz_snapshot`

The two widest untrusted-input surfaces: a disk image and a snapshot are both
"a file the user got from somewhere", and each loader walks a structure driven
by lengths and offsets that came out of that file. Both tests are bounded
(~2.0 s and ~0.1 s), deterministic (fixed seed → a failure reproduces exactly),
and take `<seed> <iters>` for a longer soak.

Three design points, each learned the hard way:

- **Seeds are synthesised, never read from `disks_5.4/` or `hdv/`.** Those
  folders track only a handful of the author's own disks; the rest come from
  the test-media archive, so a corpus-reading fuzzer would test whatever a
  given checkout happens to hold — nothing, on a fresh clone — and pass,
  which is the worst possible failure.
- **Seeds are valid containers, not noise.** Random bytes are rejected at the
  magic and never reach the walker where a bug would be. `fuzz_snapshot`
  prints its acceptance rate and asserts a floor on it, so a change that starts
  rejecting every mutant is visible instead of quietly turning the test into a
  no-op.
- **Mutation is STRUCTURE-AWARE, and this is what makes them bite.** The first
  version scattered byte-flips and could not catch a deliberately removed
  bounds check even in hundreds of rounds — the fields that matter are four
  bytes each in a 160–250 KB file, so blind flipping never lands on one. Both
  harnesses now parse the container and aim at the numbers the loader trusts:
  WOZ chunk lengths, TMAP indices and the TRKS start/count/bit-count triple;
  snapshot section lengths and names.

Verified by sabotage, which is the only evidence that matters for a fuzzer:
removing `Disk35Image::loadWoz`'s payload bounds check is caught as an ASan
fault in `cellsFromPackedBits`, and disabling `Memory::loadSnapshotState`'s
`need()` length check is caught as a heap-buffer-overflow. Note what the
snapshot one *cannot* prove: every read in `SnapshotReader` goes through an
istream over a bounded streambuf, so that layer cannot over-read by
construction — its guards exist to stop unbounded *allocation*. The real
raw-pointer parser downstream is `Memory::loadSnapshotState`, reached through
the MEX section.

**A fuzzer that never reaches the new code is a passing test that proves
nothing** *(2026-09-07)*. `fuzz_snapshot` captured its golden blob from a
*bare* `Memory` — no SmartPort hub, no No-Slot Clock, no cards — so every
section added since was length 0 and no mutation could reach its parser; and
it drove only the `transactional = true` door, which rejects any SLOT section
outright, so the Disk II v4 and SmartPort v2 tails had never been fuzzed at
all. It now captures from a **populated** machine (NSC, IWM, hub, two Sony
drives, a Disk II with media) and fuzzes the non-transactional door as well.
That is what surfaced the IWM hang (§ [IWM](#iwm-c-on-board)) — the one
defect the whole 45 000-mutant sweep produced.

They earn their keep under sanitizers; a plain build only catches an outright
crash. Run that way after touching any loader:

```bash
cmake -B build_asan -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined" \
      -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build build_asan -j8 --target test_fuzz_disk_image test_fuzz_snapshot
(cd build_asan && ctest -R fuzz_)
```

**Phosphor rules** *(2026-09-08, bug hunt #10)*. *Text wears the
phosphor*: `textLitColor()` gives the crisp text painters the mode's tint
(no persistence history — `staticTextFrameUnchanged` skips static text
repaints, which a decaying history would contradict). *No lowercase fold*:
`lookupCsbitsGlyph` draws what the dump holds (a 2513 shows `$E1`'s glyph at
`$21` — the Videx manual's "80-BF == C0-FF" rule). *Zero persistence has no
history*: `effectivePhosphorDecay` lets a decay of 0 decay at frame delta 0,
so a never-clocked canvas or a paused machine can darken. Pinned by
`mono_text_phosphor`, `phosphor_decay_zero`, `videx_lowercase_char_rom`.

## Audio

`AudioDevice`: miniaudio **interleaved stereo** float32
(`kChannels = 2`). **OS-negotiated sample rate** (often 48 kHz on Apple
Silicon) — cycle-driven sources MUST query `getActualSampleRate()`.

### Device buffer: a ladder, climbed on late callbacks (2026-11-01)

Two crackles with one cause. The Raspberry Pi build crackled unless the
user raised scheduler priorities by hand; the WASM build crackled on a
phone. Neither was a source: the per-source click meters read 0, and the
sources' own jitter buffers (the speaker's 100 ms lead, the Mockingboard's
two frames + callback span) cover a late *producer*. What they cannot cover
is a late *consumer* — the host's audio thread (in the browser, the main
thread's ScriptProcessorNode) not being scheduled before the device buffer
runs dry. POM2 opened that device with **3 × 256 frames = 16 ms** at 48 kHz
everywhere, `ma_performance_profile_low_latency`. A Pi's audio thread
shares four cores with the CPU worker, the GL thread and the compositor,
and Raspberry Pi OS's PipeWire runs a 1024-frame quantum (21 ms) above it;
a phone's browser runs the whole emulated frame between two callbacks.
16 ms underruns on every hitch.

`AudioBufferPolicy.h` (pure, pinned by `audio_buffer_policy`):

* **A ladder** of periods, powers of two from 256 (the browser's
  ScriptProcessorNode accepts nothing else) to 2048 on a desktop (128 ms)
  and 8192 in the browser. `kPeriods` stays 3.
* **A first rung per platform** (`AudioDevice::detectPlatform`, compile-time
  plus the browser's user agent): desktop 256 — unchanged; Linux ARM 1024,
  above PipeWire's quantum; browser 2048 (the 2026-10-23 measurement);
  a phone 4096.
* **A late callback** is the device's own underrun detector, with no help
  from the backend (miniaudio logs ALSA's EPIPE at DEBUG only, Pulse and
  CoreAudio say nothing): a wall-clock gap between two data callbacks
  longer than `1.25 ×` the whole buffer can only mean it emptied before the
  next request came. Anything past a second is a lid or a background tab,
  not a rung's worth. Counted in `AudioDevice::audioDataCallback`
  (`lateCallbacks()`), shown in the Audio panel.
* **The climb**: `AudioCoordinator::tick()` (once per UI frame, from
  `MainWindow::render`) feeds the device's counters to `AudioBufferLadder.h`
  — the ladder's state (window, learned rung, pin, the browser's one climb
  per load) with no device and no clock in it, pinned by
  `audio_buffer_ladder` — and moves one rung when three late callbacks land
  inside one ten-second window, through `AudioDevice::reconfigurePeriod` —
  a hot re-open that keeps the source list (`initAudio` no longer clears
  it; `shutdownAudio` still does) and tells every `RateAware` source the
  rate again, since a re-opened device may negotiate another. Logged as
  `Audio: device buffer: 256 -> 512 frames (16 -> 32 ms), 3 late callbacks
  in the last 7 s …`, so a report carries the number.
* **Remembered**: the rung reached is `audio_buffer_learned`, applied at
  the next launch when it is above the platform default, so a Pi does not
  crackle through the climb again. **Pinnable**: Audio panel ▸ Device
  buffer, `audio_buffer_frames` (0 = automatic); a pinned rung never moves.
* **The browser never re-opens the device mid-session**
  (`AudioDevice::appliesAtNextLoad()`). miniaudio's WebAudio re-open
  deletes `window.miniaudio`, closes the AudioContext and builds a new one
  under the autoplay policy; the first build that climbed a rung
  mid-session killed the page's main loop (the WASM smoke timed out on its
  pause click, 2026-11-01). So in the browser `reconfigurePeriod` only
  remembers the rung — `localStorage` key `pom2.audio_buffer_frames`, read
  by the AudioDevice constructor before the first open, because the
  device opens in `EmulationController`'s constructor, before the settings
  are restored — and one climb per session is allowed, since the late
  callbacks after it are still the old buffer's. The panel says
  "(N frames at the next load)" while a rung waits.

What it costs: latency, one rung at a time, only on the machines that
needed it — a desktop that never underruns stays at 5.3 ms. What it does
not fix: a host that cannot keep real time at all (the counter keeps
growing at the top rung; the panel says so), and the browser's
fundamental shape — audio on the main thread. An `AudioWorklet`
(`-sAUDIO_WORKLET` + pthreads, hence cross-origin isolation GitHub Pages
cannot serve without a service-worker shim) is WASM-003's territory.

### Start-up warm-up: wide, then adjusted (`AudioWarmup.h`, 2026-11-26)

The first seconds are when POM2 can least keep audio fed — shaders,
textures, the boot disk — and when the user listens most closely (the power-on
beep). Two things scratched there. The CPU worker stalled longer than the
speaker's 100 ms lead, so the audio cursor overtook its toggles and purged
them; and the device, opened at its smallest rung (16 ms on a desktop),
underran. c5b38397 delayed power-on past the first slow frames; the user still
heard it.

- **Wide**: `AudioCoordinator::restore` opens the device one rung up from
  where it belongs, at least 1024 frames (`AudioWarmup::warmPeriodFrames`;
  not in the browser, which cannot re-open before the next load, nor on a
  pinned rung), and every start (power-on, profile switch: `beginWarmup`)
  sets the speaker's lead to 300 ms. The ladder does not climb meanwhile: a
  start-up hiccup used to climb a rung and stay learned for good.
- **Adjusted**: after 3 s of steady UI frames (none over 50 ms) and no late
  callback, the lead goes back to 100 ms; the device returns to its rung at
  the first quiet moment (master peak under 0.002 for 0.25 s). A machine
  that never goes quiet (DIX's music from the first second): the threshold
  doubles every 5 s up to 0.1, and after 30 s it comes down regardless —
  one short hole rather than 64 ms more latency for the session.
- **The speaker applies a lead change only in silence**
  (`SpeakerDevice::setRealtimeLead`, which also turns this on). When no
  toggle has played for 50 ms and the lead is under half the target or over
  one and a half times it, the cursor is set back to the target, by
  inserting or skipping silence; inside a sound it never moves. This also
  fixes the lead's EROSION: before, a stall the worker resynced cost the
  lead its length for good, and the lead came back only once it had gone
  negative — through a purge. The forward catch-up threshold becomes
  lead + max(lead, 0.25 s), so lowering the lead never purges a sound
  playing with the old one.
- **The lead is the CPU's NOW minus the cursor — never a toggle's
  distance.** The worker publishes its cycle as every slice ends
  (`noteProducerNow`, from `EmulationController::runCpuSlice`). The first
  version measured "first pending toggle − cursor", judged once the silence
  had lasted 50 ms: by then that distance is how short the REST was, not
  the lead. On Micro Sokoban's music (notes, short rests) every note read
  as "2-5 ms of lead", was pushed back 95 ms, and the backlog was purged in
  a lump every few notes — the user heard the tempo slow, then jump
  (measured in the GUI: a re-timing every 1-2 s and ~6000 toggles dropped
  every 4 s; after the fix, none). It is the Mockingboard's Digidream 1
  lesson again, word for word: *pace against CPU-now, never against the
  last write* (`Mockingboard.cpp`). Any future cycle-stamped source that
  needs a lead must take it from the producer's clock.
- **The invariant, counted**: `droppedToggleCount()` and
  `cursorMoveCount()` — every toggle not played, every cursor move other
  than by playing. Both stand still while a tune plays right. The Audio
  panel shows them; `audio_warmup` § 6 sweeps rests of 5-300 ms × device
  buffers of 256-2048 frames with a worker that makes a 20 ms frame at once
  and requires zero of each after the first second, and every note on time
  to the millisecond (the first version fails it 40 times).
- The synchronous SDK (libretro) never calls `setRealtimeLead`: its speaker
  keeps the former fixed 100 ms and thresholds to the cycle.

[F] Every constant is judgement (`AudioWarmup.h`). Pinned by `audio_warmup`
(the policy with a fake clock; the speaker's re-timing in silence, the tempo
invariant above, and no purge when the lead comes down mid-tone).

### The crackle detector (2026-09-09)

`AudioSource::clicksPerSecond`: `AudioDevice::mixSources` counts, in each
source's OWN output before it is summed into the bus, the frame-to-frame
jumps larger than `kClickThreshold` (0.10 full-scale, the previous buffer's
last frame included), and publishes the rate once a second. The Audio
panel prints it next to the meter of any row that has one — a sampled or
synthesised source should read nothing, the 1-bit speaker legitimately
steps on every toggle. Pinned by the ctests `floppy_sound_crackle` and `printer_sound_crackle`.

The per-source tally is pre-sum, pre-pan, pre-gain by construction, so it
cannot show a crackle the *mixer* makes (clipping, a pan flip, a source
removed mid-stream); `AudioDevice::getMasterClicksPerSecond` counts on the
clamped bus inside the loop that already touches every frame and the Master
row prints it. `PrinterSoundDevice::schedule` drops a grain with `>=` on the
`kMaxAheadSeconds` cap, so its cursor is strictly increasing
(`printer_grain_pileup`). A lost or changed OS playback device is re-opened
*(2026-11-05; it used to leave the session silent — `initAudio` ran only from
the constructor)*: `AudioCoordinator::tick` asks `AudioDeviceWatch` once per
frame, which answers on three signals — the backend rerouted the output
(re-opened so the sources synthesise at the NEW device's rate instead of
through miniaudio's linear resampler), the backend reported a stop POM2 did
not ask for, or no data callback for 2 s (the catch-all for backends that say
nothing) — and retries a machine with no output on a 2 → 30 s back-off.
`AudioDevice::reopen` keeps the source list and re-announces the rate. Never
in the browser. Policy pinned by `audio_device_watch`; the thresholds are
[F] and no backend was unplug-tested. History: CHANGELOG 2026-09-09 (bug hunt #13).

### One mix law, two call sites (`AudioMix.h`, 2026-09-12)

There were two mixers. `AudioDevice::mixSources` is the one the emulator
plays through; `Pom2Core::pullAudio` — the public C++ integration API in
`include/pom2/core.hpp` — hand-rolled a second one: speaker + cassette +
ONE Mockingboard, summed and clamped. No pan, no master volume, no mute,
no mono downmix, no suspend, no meters, and no second sound card, so an
embedder heard silence from a Phasor, an Echo+ or a second Mockingboard
that the GUI played fine. Divergence like that is not fixed once — the
master ramp and the click tallies would each have missed the API again —
so the law moved to `AudioMix.h` **unchanged** and both call sites run it
over their own `MixBusState` (scratch + gain ramp + trace + meters) with
their own `MixParams` (resolved master gain, mono, suspend, rate).
`AudioDevice` keeps the user-facing atomics and resolves them per buffer.

A mixer also **walks the bus** now: `SlotPeripheral::audioSource()` is on
the base class (the three sound cards already declared that exact
signature), so nothing has to know card names to find their audio. Pinned
by `audio_mix_law`, control included (a Disk II offers no audio source).

### Speech on the emuCycles timeline (2026-09-12)

`Ssi263::write` is the CPU-NOW half — it drives the phoneme countdown and
A/!R, both guest-visible. The RENDERING half travels separately:
`queuePlaybackEvent(reg, val, cycle)` stamps the write, and
`fillAudioTimed` renders the segments between events, so a phoneme starts
on the sample its cycle falls in. Before this the audio side took every
write at CPU-NOW while the card's PSG writes replayed through a ~40 ms
jitter buffer, so on a Sound II the speech ran a whole buffer ahead of the
music it shares a speaker with, and every phoneme boundary was quantised
to the CPU worker's chunk. The audio side keeps its own shadow of the
three registers that affect the waveform; they are derived state and stay
out of the snapshot blob (`kSnapshotBytes` unchanged), re-primed from the
latched registers on a restore. `EchoPlusCard` keeps the untimed path on
purpose — it carries no cycle cursor to align to. Pinned by
`ssi263_speech_timeline`, with the untimed path as the control.

### The diagnostic capture is one acquisition (2026-09-12)

`MockingboardCard::captureDiagnostics()` / `PhasorCard::captureDiagnostics()`
take the card mutex **once** and return every register, counter and chip
state the panel shows. The panel used to call `peekViaRegister` ×9 per VIA,
`getAyRegister` ×16 per chip and `snapshotSsi263` one at a time: 51 locks
per rendered frame on a Mockingboard, 82 on a Phasor, at 60 Hz, on the
mutex the realtime audio thread takes on every callback. The cost that
matters is not the traffic — the panel displayed a machine state that never
existed, VIA1 read at one instant and VIA2 fifty acquisitions later. Pinned
by `card_diagnostics_atomic` (200 000 captures under a concurrent writer
never see the two chips more than one write apart).

### Stereo bus (2026-08-01)

The bus went stereo because the AY cards are stereo in hardware, and the
mono sum destroyed the pan their music writes. MAME references, all in
`bus/a2bus/a2mockingboard.cpp`:

| Device | Routing | Lines |
|---|---|---|
| Mockingboard / ayboard | one 2-channel speaker, AY1 → ch 0 (L) @0.5, AY2 → ch 1 (R) @0.5 | `:159-165` |
| Mockingboard speech (Votrax SC-01) | **both** channels @1.0 → centred | `:186-189` |
| Phasor | second 2-channel speaker; audible result L = ay1+ay2 (VIA1 pair), R = ay3+ay4 (VIA2 pair) | `:192-208` |
| Echo+ (TMS5220) | `front_center` | `:210-219` |

Two contracts, so cards migrate one at a time:

- **Mono** — `fillAudioBuffer(out, n)`, unchanged. The mixer places the
  result with `AudioSource::pan` (-1 L … 0 centre … +1 R). The law is a
  **balance**, not constant power: centre is unity on *both* channels, so
  making the bus stereo moved no existing source. Speaker, cassette and
  both floppy-sound devices stay here, with a UI pan knob (persisted:
  `speaker_pan`, `cassette_pan`, `floppy_sound_pan[_35]`).
- **Stereo** — `fillAudioBufferStereo(l, r, n)` returns true when the
  source filled two planes itself; `pan` is then ignored, because the
  card's wiring is the authority. Mockingboard, Phasor and the Echo+
  (TMS5220) implement it; the first two keep the mono path as `0.5 * (L + R)`, which is *bit-for-bit* the
  pre-stereo render (`/3` per side folds to the old `/6`, `/6` per side
  to the old `/12`).

`AudioDevice::setMonoDownmix` folds the whole bus to `0.5 * (L + R)` on
both channels — for mono playback gear, and for anyone who does not want
a single-AY tune (DD2 never touches chip 2) arriving from the left
speaker only. Off by default; persisted as `audio_mono_downmix`. Master
metering is per channel (`getMasterPeakL/R`); `getMasterPeak()` is the
louder side. Pinned by `tests/audio_stereo_test.cpp` — pan law, stereo
passthrough, downmix, per-chip placement on both cards, the mono
fold-down identity, and a card mixed next to a centred source.

### Speaker

`SpeakerDevice` (`AudioSource`), based on MAME's oversampled speaker (`spkrdev.cpp:74-327`).
CPU records each `$C030-$C03F` toggle with sub-instruction timestamp
(`cycleCounter + cpu->getCurrentInstructionCycles()`) into 16 K ring.
Audio thread: 4× oversample, each sub-sample the rectangle-integrated
level over its complete fractional CPU-cycle window → 64-tap
**Blackman**-windowed sinc (cutoff sr/4), normalised by the kernel's
signed sum (unity passband gain) → DC blocker whose pole is 0.995 at
44.1 kHz and follows the rate (`pow(0.995, 44100/sr)`), so the bass is the
same at 44.1, 48 and 96 kHz (2026-10-05). Auto catch-up if drain >
100 ms. Pinned by `speaker_audio_quality` (ultrasonic rejection, bass
consistency, callback-size independence).

### Cassette

`$C020` output toggle / `$C060` input comparator sign. Separate
`AudioSource`. `CassetteDeck_ImGui` uses Font Awesome
(`fonts/fa-solid-900.ttf`), falls back to `?` if missing.
Auto-rewind 500 ms is opt-in, default off.

**Round trip through the real ROM** — Monitor `WRITE` on one machine, `READ`
on a fresh one: 16/16 bytes back through `.aci` and `.wav`, 11025-48000 Hz,
8- and 16-bit, NTSC and PAL. The header measures 652 cycles per half
(784 Hz for a nominal 770), well inside `RDBIT`'s 720-2244 window. Loader
rules: `WAVE_FORMAT_EXTENSIBLE` (tag `$FFFE`) takes its real tag from the
SubFormat GUID's first two bytes; a `data` chunk longer than the file is
clamped to what is there; the zero-crossing threshold is the signal mean
(a linear pre-pass, clamped to ±0.9 × peak), so a line-in rip riding on a DC
bias decodes; a capture auto-started inside `toggleOutput()` records its
baseline post-toggle, in phase with real hardware and `--rec`; `$C060`/`$C068`
never reach the deck on a //c-class machine: the 80/40-column switch on a //c,
reserved (bit 7 reads 0) on a //c Plus, which has no such switch.
Pinned by `cassette_hostile`. Known limits: 24-bit PCM is refused with an
accurate message; a rewind across a live capture keeps `recordedDurations`
(cassette output never bumps the media epoch — a design call, documented in
the header). The old CLI suffix finding is resolved: `resolveSaveTapePath`
keeps an existing `.aci`/`.wav` suffix (case-insensitive), otherwise appends
the format hint or `.aci` by default. Thus `--save-tape out.mp3` produces
`out.mp3.aci`; it does not encode MP3. Explicit `.aci`/`.wav` suffixes win over
`--save-tape-format`. Direct `CassetteDevice::saveTape` callers must supply
the desired suffix themselves; that method writes WAV only for `.wav`, ACI
otherwise. Historical finding: CHANGELOG 2026-09-09 (bug hunt #17).

### Mockingboard

**Upstream state of the 6522 (`6522via.cpp`), as of 2026-11-01** — from
`docs/audits/parite-6522via-2026-11-01.md` (39 citations dated over 69
revisions, no pin, **no bug**). The timer column is where MAME changed under
POM2's feet and POM2 had already moved, on hardware evidence:

| Behaviour | `mame0287` | `master` | POM2 | Source above grade D |
|---|---|---|---|---|
| T1/T2 read-back, `e` cycles after the CxH write | T1 `N - e`, T2 `N + 3 - e` | `N + 1 - e` (`33d8aca83c`) | `N + 1 - e` since `c58528ac` (2026-09-02) | [B] WDC § 2.6; [A] TRIBU, mb-audit |
| IFR.T1 / IFR.T2 raised at | N+3 | N+2 (`33d8aca83c`) | N+2, pin at N+3 (`ifrFresh_`, 2026-10-31) | [A] mb-audit T6522_F/10/11; [B] Rockwell fig. 15 "N + 1.5 cycles" |
| Free-running T1 period | latch+3 | latch+2 (`33d8aca83c`) | latch+2 since 2026-06-12 | [A] MAD EFFECT (`20280 - 2`) |
| Reload after a one-shot | no (`0xffff - elapsed`) | yes (`33d8aca83c`) | yes since `fe596777` (2026-10-27) | [A] mb-audit T6522_9 |
| ACR → continuous re-arms a stopped T1 | yes (`:1036-1040`) | no (`33d8aca83c`) | no since 2026-10-27 | [A] mb-audit T6522_1 |
| PB7 on a one-shot | forced 1 | toggled if ACR.7 | toggled if ACR.7 | [B] WDC § 2.6 |
| PB7 when ACR.7 = 0 | unchanged | unchanged | **held at 1** | VICE (D); POM2 cites a die analysis — unsettled |
| PA latch after IFR.CA1 is cleared | transparent | **always latched** (`9d7234409c`) | transparent | [B] WDC § 2.1, MOS 1977 § C → **AMONT FAUX 4** (MAME master) |
| RES | touches neither counters, latches nor SR | same | same | [B] Rockwell "RESET (RES)", WDC § 3.9 (MAME master loses T2: **AMONT FAUX 5**) |
| SR, 8-bit T2 in SR mode | partial | redone (`33d8`, `d59e`) | **not modelled** (documented) | — |

Post-`mame0287` upstream fixes **taken**: the whole timer side of
`33d8aca83c` (part of it was in POM2 before that commit — period, the -1
bias — the rest came after, with hardware sources besides `master`).
**Not taken**, deliberately or for want of a model: the SR side of
`33d8aca83c` and `d59ea3614b`, the 8-bit T2 in SR mode, and `9d7234409c`
(permanent latch) — rightly. `mame0287`'s timers are three `AMONT FAUX` in
themselves (read-back one cycle low, IFR one cycle late, free period
latch+3).

**6522 timer flag vs /IRQ pin** *(2026-10-31, mb-audit)*. A T1/T2 underflow
raises IFR on the cycle the counter shows $FFFF — N+2 after the CxH write —
and `Via6522::irqOut()` holds a flag raised on the last advanced cycle off the
pin for one more (`ifrFresh_`). The real 6502 samples IRQ on an instruction's
penultimate cycle, POM2 at its boundary; the one-cycle hold makes them agree,
so interrupts land where MAME's `TIMERn_VALUE + IFR_DELAY` (N+3) put them —
the French Touch pins are untouched — while polled IFR reads are now exact
(mb-audit T6522_F/10/11). AY bus: every non-READ function releases it and
port A reads $FF (mb-audit TestAYReadHiZ, 21:14); a WDC 65C22 may hold the
value, which mb-audit only warns about. All four `mb_audit` configurations
pass, reset tests included.

**VIA ↔ AY bus rules** (history: CHANGELOG 2026-09-08 bug hunt #5,
2026-09-12 bug hunts #18 and #19; the speech wiring is under
§ Variant::SoundII, the rewind under § Rewind):

* **Ports are read from the pins.** Port changes are detected on, and
  handed over as, `readPortB()` / `readPortA()` (MAME `output_pb()` =
  `(out & ddr) | ~ddr`), so an undriven PB2 (the AY's /RESET) floats high
  and a DDR write that moves a pin is an edge. **An ORB store is reported
  only when a pin moves** — a same-value store is invisible to the AY
  (R6522 pin logic; AppleWin GH#320, measured on a real Mockingboard), so
  a held WRITE does NOT re-strobe R13. POM2 followed MAME
  `6522via.cpp:847-853`'s every-store dispatch from 2026-10-03 to
  2026-11-01; that is an AMONT FAUX (audit `parite-queue-audio`), pinned
  the right way round by `mockingboard_bus_edges`. What the AY does when
  PA changes under a *held* WRITE is an admitted unknown (`Ay3_8910.h`,
  `[F]`). The Phasor's active-low chip selects PB3/PB4 follow the same
  pin-edge rule.
* **`$C0(8+n)X` is the floating bus** — MAME's ayboard base ends
  `read_c0nx` on `return get_open_bus();`, and AppleWin agrees — on the
  Mockingboard and the Phasor.
* **The panels' counter read-back** goes through
  `Via6522::counterReadback(t2, high)` (`written + 1 - elapsed`), the value
  the guest reads; the two `*_t1_irq_phase` probes measure against it.
* **Sound II CA1** latches on the SSI263's A/!R only while the SSI's IRQ
  enable is latched (`Mockingboard.cpp`, AppleWin's SetSpeechIRQ): in mode
  00 D7 still reports, but IFR.CA1 stays clear.
* **The device's rate is the device's**: `AudioDevice::initAudio` asks
  miniaudio for `sampleRate = 0` (it only adopts the hardware rate on that
  value, `miniaudio.h:42543`), and every source synthesises straight to
  `getActualSampleRate()`, as the RateAware contract in `AudioSource.h`
  describes. Several Mockingboards / Phasors / Echo+ cards may be plugged
  (`SlotConfigurationCoordinator::isMultiInstance`; TRIBU needs two).
* **A register write splits the sample it falls in**:
  `ay::integrateChipTicks` is the integral over N base ticks,
  un-normalised, and both render loops apply each event at its own
  sub-sample position (a volume-PWM digidrum is all CPU-driven edges); the
  Phasor keeps the whole-sample path for a clock-scale event.

Pinned by `mockingboard_bus_edges`, `testUndrivenResetPinFloatsHigh`,
`testSsiModeGatesCa1` (`mockingboard_smoke`),
`testAyBusUndrivenSelectsFloatHigh` (`phasor_card_smoke`) and
`mockingboard_audio_quality::testPwmSubSamplePlacement`.

Sweet Microsystems: two 6522 VIAs each driving an AY-3-8910. No ROM
— VIAs decoded in the slot ROM window, A7 selecting the VIA (`$Cn00-$Cn7F`
VIA#1, `$Cn80-$CnFF` VIA#2, A0-A3 the register, A4-A6 partial-decode mirrors)
via `slotRomRead`/`slotRomWrite`.

VIA → AY (Sweet; [D] AppleWin `Mockingboard.cpp:350-353`, `:253` @ 6c579da5):
```
Port A       → AY data bus (D0..D7)
Port B bit 0 → AY BC1
Port B bit 1 → AY BDIR
Port B bit 2 → AY /RESET (active low; 1 = running)
```
{BDIR,BC1}: 00=INACTIVE, 01=READ, 10=WRITE, 11=LATCH-ADDR. Drivers
emit PB = `$07 → $04 → $06 → $04`. PB2 stays high; `/RESET` only on
PB=`$00`.

**6522 subset**: A/B + DDR, T1 (latch + counter, one-shot +
continuous), **T2 (one-shot, timed phase-2)**, IFR/IER (T1/T2 bits
6/5; bit 7 dynamic from `ifr & ier & 0x7F`). T1CL read clears
`IFR.T1`, T2CL read clears `IFR.T2`. T1L-H ($07) write ALSO clears
`IFR.T1` (MAME `6522via.cpp` VIA_T1LH: `m_t1lh = data;
clear_int(INT_T1)` — no counter transfer, no restart; an earlier
POM2 note claimed the opposite). IER bit 7 set-vs-
clear (`$C0` enables, `$40` disables). **T1's PB7 square wave (ACR.7) and
port-A input latching on a CA1 edge (ACR.0) are modelled** as of 2026-09-07 —
`t1Pb7` (`Via6522.h:131`, MAME `m_t1_pb7`) is OR'd into `readPortB()`
*ignoring DDRB* (`6522via.cpp:605-630`), forced low by a T1C-H write
(`:934`) and **toggled** on the armed one-shot underflow (MAME `mame0287`
`:544-549` forces it high; die analysis and VICE toggle it — table above);
the continuous-mode
toggle handles a lazy sync that crossed several periods at once, which is
POM2's own problem and not MAME's — and since 2026-09-08 (bug hunt #8) that
collapse counts underflows with a **ceiling**, not floor+1: a slice ending
exactly on an underflow swallowed a whole period and inverted PB7, breaking
`advance(n) == n × advance(1)`, the identity the lazy sync and the batched
disk-turbo path rest on (pinned in `via_t1_continuous_period`). Same pass:
**an ACR write leaves a running T1 alone**. MAME's re-arm on the switch to
continuous round-trips the counter through a uint16, which is the identity
except in the two cycles before an underflow, where 0/1 wrap to $FFFE/$FFFF
and the pending interrupt moves 65536 cycles out. Since 2026-10-27 an ACR
write arms nothing at all, not even a *stopped* T1 — only a T1CH write arms
it ([A] mb-audit T6522_1 on real Mockingboards; die analysis, VICE; MAME
master dropped the re-arm too — table above). `latchPortAOnCa1()` (`Via6522.h:579`,
`6522via.cpp:1107-1110`) runs *before* IFR.CA1 is raised, and `latchedPortA()`
is what a read returns. The **complete** not-modelled list lives at
`Via6522.h:30-43` and is now honest about what is missing and why: the SR
shift register; CA2/CB1/CB2 entirely (no input pins, no handshake or pulse
output modes, no IFR.CB1/CB2/SR sources — CA1 exists only as an edge
injector); **port-B input latching (ACR.1)**, which latches on a CB1 edge
this model has no CB1 for; PB6 pulse counting for T2 (ACR.5 is honoured as
"stop counting phase 2", but no POM2 card wires PB6); and port-B external
inputs (`readPortB()` pulls DDR=0 pins high — the AY read strobe is on port
A, which does have `setPortAInput`). PCR is partly modelled: CA1 edge select
and CA2-mode IFR masking are honoured. **T2 underflow: IFR.T2 at N+2, /IRQ at
N+3.** The T2CH write pre-biases the counter by 2 so `advance()` raises the
flag at N+2 ([A] mb-audit T6522_11), and `ifrFresh_` holds it off the pin one
cycle, which lands the interrupt where MAME's `TIMER2_VALUE + IFR_DELAY`
(`6522via.cpp:959` @ `mame0287`) puts it — see *6522 timer flag vs /IRQ
pin* above. This is the per-frame sync French Touch / DIX
drive: `T2 = 7512 − latency`, IRQ → mid-scanline beam-race. Pinned
by `via_t2_timing`; PB7 and the port-A latch by `via_t1_continuous_period`.

**AY-3-8910 synthesis** runs on the audio thread inside inner
`AudioSrc`. The CPU queues every register write with its emuCycles stamp
(`AyEventRing`); the callback takes the due events under `mtx` (plus a
32-byte snapshot of both banks only to seed its own `liveRegs` on the first
fill and after a timeline break), releases, and synthesises lock-free while
replaying them. The generators, mixer
and band-limiting live in **`AyPsgSynth.h`, shared with `PhasorCard`**
(extracted 2026-08-01 — the two cards had carried verbatim copies and
drifted). 17-bit LFSR `x^17 + x^14 + 1`; MAME-verbatim 4-flag envelope
state machine (all 16 shapes pinned against MAME's step sequence).
Both chips sit on the stereo bus — AY1 left, AY2 right, matching
MAME `a2mockingboard.cpp:161-165` → [§ Stereo bus](#stereo-bus-2026-08-01).

The [2026-10-03 MAME audit](docs/mockingboard_mame_audit.md) records the
fixed tone-modulation phase loss, repeated ORB envelope stores and reset
deselection, with differential tests and the remaining fidelity limits.

Four properties the audio path depends on, each of which was broken
until 2026-08-01 (full reasoning + numbers → `CHANGELOG.md`):

* **Band-limiting.** MAME never renders at the output rate: its stream
  runs on the chip's clock/8 grid (`ay8910.cpp:1298`) and
  `src/emu/resampler.cpp` decimates. POM2 renders straight to the
  device rate, so `renderChipSample` **box-integrates** the mixer over
  the ~2.9 base ticks each output sample spans. Point-sampling instead
  put 7 % of output power into inharmonic fold-back; integration gives
  0.51 %. Cost 0.67 % of a core per chip.
* **The event queue is a jitter buffer, not a chase.** The CPU worker
  publishes ~17045 cycles of writes per burst; one callback covers
  ~5937. Un-rendered events STAY queued and the cursor runs about one
  burst *behind* `latestAyEventCycle_`, deadbanded. Never set the
  cursor to `pending.back().cycle` — that is zero lag, and it collapsed
  ~90 % of writes onto the buffer edge.
* **DC blocking.** The channel model is unipolar, so gating channels
  and changing volumes steps the offset. 2-pole Butterworth 20 Hz high-pass,
  matching MAME's default per-speaker filter
  (`src/emu/audio_effects/filter.cpp:39-44`). One per side since the
  card went stereo — MAME really does put one on each speaker, and the
  filter is linear so the fold-down is unchanged.
* **Stereo placement.** Chip 0 → left, chip 1 → right, `/3` per side
  (`a2mockingboard.cpp:161-165`); the Sound II's SSI263 is added to
  both sides at unity, because MAME centres the card's speech chip
  (`:186-189`) and there is one speech chip, not one per side. Phasor
  splits by VIA pair, `/6` per side. Full contract → [§ Stereo
  bus](#stereo-bus-2026-08-01).

The AY tick rate derives from the **unaccelerated slot bus** clock,
not an accelerator's CPU clock — pin 22 is the phase-0 line, so PAL runs at
1 015 625 Hz (12 cents below NTSC). Three clocks reach the card:
`setCpuClock` (accelerated, fanned out by `applyAcceleratorClock` and
`setVideoStandard`) drives only what is counted in CPU cycles — the
audio replay pacing and the SSI263's phoneme timer — while
`setStandardClock` (the un-multiplied standard clock, from
`setVideoStandard` and Slot Config Apply, never from the accelerator path)
feeds `SlotBusClock` (`SlotBusClock.h`): the AY `ticksPerSample` derives
from it, and the lazy sync advances the VIAs by `busTicks(cpuCycles)`, a
CPU→phase-0 divider with a fractional carry that passes through at ratio 1.
`setMachineCpuClock` supplies the divider's CPU rate without menu pacing.
Before 2026-09-29 a TransWarp made every note 3.5× sharp and every T1-paced
tune 3.5× fast. Since 2026-11-09 the Mockingboard and Phasor also consume
`setMachineCpuClock`: their VIA dividers use the machine's CPU clock without
menu pacing, so x2/x4 fast-forward both VIAs along with the machine while a
hardware accelerator still leaves phase 0 alone. AY event replay and its
jitter-buffer lag scale by `setCpuClock / setMachineCpuClock`; the tone
generators retain their nominal clock and pitch. The timer matrix in
`accelerator_clock_chunk` covers PAL/NTSC, x1/x2/x4, half speed, MAX and a
TransWarp; `mockingboard_audio_quality` covers dense replay at x4 on desktop
and browser buffer sizes, also combined with a hardware accelerator.
The same machine-clock contract now covers MouseCard's MCU, E-Z Color's
VDP, SNES MAX's seven-tick latch and Echo+ TMS5220's VIA. Echo+ keeps its
speech/PCM conversion on the paced CPU clock. `snesmax_card` and
`echoplus_tms5220` cover speed transitions; Phasor PWM replay is covered by
`phasor_timeline`. SoftCard Z80, SoftCard II, Premium SoftCard, Applicard,
ALS CP/M, Liron and Workstation Card now use the machine clock for their
guest-cycle budgets too. ClockCard and MouseCardAppleWin preserve pending
timer phases across menu changes and rescale them on hardware-clock changes.
ClockCard's calendar still uses host civil time. Remaining CPU-1 work concerns
SSI263 guest timing, hybrid speech/PCM timelines and the Super Serial Card's
guest-timer versus external-transport contract.
Handing the cards the speed-scaled clock instead was tried and
withdrawn on 2026-11-06: `setStandardClock` carries two meanings a speed must
treat differently. As a RATIO against the CPU clock (`SlotBusClock`: the VIAs,
the Disk II sequencer's steps, the SoftCard Z80) it must follow the speed, or a
fast-forward is not one. As an ABSOLUTE rate that turns physical time into
cycles (the Sony platter's RPM, a WOZ FLUX track's 125 ns ticks, the SSI263's
XCK) it must stay nominal, or at 2× a FLUX track and a 3.5" platter turn half
as fast as the sequencer and the IWM expect, and the disk stops reading. The
fix separates machine time from wall time in the card clock API, card by card.
Until `setStandardClock` is first
called the card follows the CPU clock (hand-built cards in tests). Pinned by
`mockingboard_smoke`, `phasor_card_smoke` (3.5× cases) and
`accelerator_clock_chunk`. The **event queue** it once lacked arrived on 2026-09-09:
`PhasorCard`'s own `AyRegEvent` / `ayEvents_` replay register writes at
their `emuCycles` stamp exactly as the Mockingboard's do (pinned by
`phasor_timeline`). Since 2026-09-12 neither card holds that queue
in a `std::deque` — both use `AyEventRing`, a fixed-capacity ring allocated
once, because the audio thread was calling the allocator on every block
boundary (see `AyEventRing.h`).

Each VIA `irqOut() = (ifr & ier & 0x7F) != 0`; OR'd onto slot IRQ.

**Lazy timer sync** (`syncToCpuCycle()`): every `slotRomRead/Write`
catches VIAs up to `cpu_->getCycleCountNow() + 1` first. The **+1**
lands the sync on the access's DATA cycle — the last cycle of the
instruction performing it, where a real 6522 has already decremented
T1/T2 on that φ2. `getCycleCountNow() = cycleCounter + cpu.cycles` and
`cpu.cycles` does not yet count that in-flight data cycle (`SBC $C404`,
a 4-cycle abs read, syncs with `cpu.cycles == 3`), so without it every
Mockingboard MMIO counter read was one too high. That only shows on a read
taken against a FREE-RUNNING underflow — closed-loop re-arms (Nox/Skyfox,
TRIBU's raster, `via_t1_rearm_chain`, `dix_menu_raster_probe`) cancel a
constant offset — such as OLDSKOOL's stable-raster T1-IRQ handler, which
phase-dispatches on T1CL (history: CHANGELOG 2026-09-02). Pinned by
`mockingboard_t1_irq_phase`. **Gotcha**:
`advanceCycles` (the end-of-step batch) syncs to
`getCycleCountNow() - cycles`, not `now` — `cycleCounter` is bumped
before slot dispatch but `cpu->cycles` hasn't been zeroed yet, so the
naive `now` over-counts by one instruction (broke Nox/Skyfox/Broadside
T1 IRQ detection until 2026-05-25). MMIO (`+1`, the data cycle) and
batch (instruction end) converge for a load. Pinned:
`mockingboard_sync_smoke::testNoEndOfStepOvershoot`.

#### The AY-3-8913 (AUDIO-014)

Most Mockingboards after the first two or three models, the ReactiveMicro
clones and the Phasor carry **AY-3-8913**s — the 24-pin 8910 without I/O
ports. Two separate things differ from the 8910, and POM2 models them
separately:

- **What it reads back** — `Ay3_8910::chip`, since 2026-11-01. R7 reads
  `& $3F`, R14/R15 read `$0E`/`$0F`. [A] mb-audit #22 (tomcw, three boards);
  [B] GI 1982 Data Catalog pp. 5-19, 5-22 ("no ports are available on the
  AY-3-8913"). Slot cards are 8913s, the Mockingboard 4c an 8912.
- **How it sounds** — the *voicing*, `pom2::ay::Voicing` (`Ay3_8910.h`,
  modelled in `AyPsgSynth.h`), since 2026-11-29. Setting
  `mockingboard_ay_voicing` = `8910` (default) | `8913`, for every AY in the
  machine (Mockingboard incl. 4c, Phasor, Echo+). Audio Mixer and
  Mockingboard panel ▸ *AY sound chip*; headless `--ay-voicing 8913`; per
  socket in code (`setAyVoicing(chip, v)`; unset follows the setting). A
  listening choice taken live, read once per audio buffer: no rebuild, so
  no `SettingRebuild`, nothing in a snapshot or a session.

**The model.** An 8910's counters fire when they reach *or pass* the period
([D] MAME `ay8910.cpp` @ mame0288 (2c38dc6e) :1077-1082, :1120). The 8913's
fire on **equality** and otherwise wrap: 12 bits for a tone, 16 (behind the
/2 prescaler, so 17 bits of clock/8 ticks) for the envelope. A period
lowered below the running count is missed: the output **holds** for
`4096 - count + period` ticks (≤ 32 ms at 1 MHz) for a tone and up to 131072
ticks (~1 s) for the envelope. Period 0 is met at the wrap. After /RESET the
three tone counters free-run in lock-step, so notes written at different
moments line up. The noise counter is left as the 8910's.

**The evidence** (none of it measured by POM2 — recordings and code by others, read and replayed):

| Grade | Source | What it shows |
|---|---|---|
| A | tomcw, AppleWin #1330 (2024-09-24) | mb-audit tone test: three channels at one period stay phase-aligned on an 8913, interfere on an 8910/YM2149 (setup writes ~262 cycles apart) |
| A | tomcw, #1330 + tomcw/Cybernoid #1 (2023-04-05) | Cybernoid's channel A, re-periodised every 20 ms (489 ↔ 205): on a real 8913 at 1 MHz it "decays to zero, then there's a new spike when the amplitude changes" — a HELD level through the card's AC coupling, not a mute; far better at the Phasor's 2 MHz |
| A | tomcw, #1330 (2024-10-13) | periods $400/$440/$480 on the Phasor's two 8913s: each pair in sync; $400/$401/$402: plain beating on both parts |
| A | French Touch, fenarinarsa.com/?p=3183 (2024-05-19) | envelope basses "buggy" on every 8913 (SMS Mockingboard M, RM 2.1/2.2, RM Phasor, an 8913 in a 4C, an Arduino at 2 MHz); YM2149 and AY-3-8910 fine. Captures: the envelope frozen at a level for many tone cycles; "still the same" at 2 MHz |
| A | French Touch, YouTube `_qslugOY2Dw` | Digidream SID Voice Edition on one Mockingboard, 8913 and 8910 alternating every ~5 s |
| D | AppleWin branch GH1330-AY-3-8913 @ 0ebebf93 (2024-10-06, unmerged) | tomcw's theory: an R1/R3/R5 change MUTES the channel until a global 12-bit counter equals the period |
| D | MAME mame0288 `ay8913_device` | an 8910 with no ports; "AY-3-8913 die is unknown" |
| F | POM2 | the mechanism: equality comparators |

**Why equality and not tomcw's mute.** The mute leaves no level for the AC
coupling to spike on, and the real Cybernoid trace spikes at every volume
change. Equality yields a held level, gives the lock-step after /RESET for
free (it *is* the "global counter" while the periods are 0), and a gap that
halves at 2 MHz. Rendering tomcw's own real-hardware Cybernoid recording
(Cybernoid v5 disk, //e, Mockingboard slot 4, `--ay-voicing`) and counting
20 ms frames with ≥4 edges, 4.95-5.75 s after the tune starts: POM2-8913
agrees with the real 8913 on 80 % of frames, tomcw's mute model on 55 %,
the 8910 renders on 20-35 %; the 8913 render reproduces the real one's
burst-spike-spike pattern almost frame for frame. Digidream SID (DIX, //c
PAL, corpus `dix-digidream-sid-iic`) against FT's video, 32-band spectra per
5 s window: in all 7 windows the POM2 voicing that matches the chip on
screen is the closer one (margins 0.06-0.33 dB — a direction, not a fit).

**Still F**, and what would settle it: the comparator itself (a scope on one
8913 channel with a tone period lowered below the running count at a known
cycle — the gap should be `4096 - count + period` base ticks — and the same
for R11/R12; or a die photograph); the envelope half rests on FT's captures
alone, and FT also report that with R7 = $FF the envelope bass sounded right,
which this model does not explain; period 0 and EP 0 on the 8913; the noise
counter. The VGM capture names the part (`$78` = 2, [D] libvgm `ayintf.h` @
c5c03a2c `AYTYPE_AY8913`) when both sockets are voiced as 8913s. Pinned:
`ay8913_voicing` (the 8910 tick model hashed against the tree before the
voicing, d5875c51; the 8913 gaps exactly), `ay_music_export` (the card render
and the VGM byte).

**Tear-down**: remove `AudioSource` from `AudioDevice` BEFORE
destroying the card. Persisted per instance as
`mockingboard_slot<N>_volume` / `_muted` (same shape for every sound card,
`AudioCoordinator.cpp` `slotSettingsKey`); the legacy
`mockingboard_volume` / `mockingboard_muted` are still written and are what
restore falls back to. Pinned: `mockingboard_smoke`,
`mockingboard_sync_smoke`.

### Music and audio capture: VGM / YM / WAV (`AyMusicExport`, `WavRecorder`)

AUDIO-013. **The VGM is exact by construction**: `MockingboardCard::queueAyEvent`
is the one place every AY store and /RESET passes, already stamped with
`busNow_` for the audio thread; `startAyCapture` copies the two register
banks as the initial state and appends each event to a capture under the
card's `mtx`. `busNow_` counts BUS ticks (the stock clock, never an
accelerator — `SlotBusClock.h`), so the capture's clock is
`busClock_.busHz()` and a write lands on sample
`floor((cycle - start) * 44100 / busHz)`. VGM 1.71 ([B] vgmrips
specification): `$A0 aa dd`, bit 7 of `aa` = the second chip, bit 30 of the
`$74` clock = dual chip; a /RESET becomes fourteen zero stores. YM5 is one
chip at one frame a step (R13 = `$FF` when unwritten, registers masked to
their bits so YM5's effect flags stay off) — lossy by design; VGM is the
exact one. **The Phasor is not recorded**: four AYs, VGM holds two.

The WAV is the bus the speakers get: `AudioDevice::mixSources` pushes its
post-master, post-clamp buffer into an `AudioCaptureRing` (SPSC, allocated
once, drops and counts when full — never blocks the realtime thread; inline,
so binaries linking `AudioDevice.cpp` need no new source). The GUI drains it
once a frame outside `stateMutex`; `WavFileWriter` streams to a temp sibling
and publishes on close. In `pom2_headless --wav` the device is
**Offline** and the tool mixes after each frame exactly the samples the
emulated cycles owe, so two runs give the same file
(`headless_audio_capture_repeatable`, with `tests/testport/tune.bin`).

### AY Keyboard (`src/aykeys/`, `Pom2AyKeysHost`, `MainWindow_AyKeys.cpp`)

Tools ▸ Sound ▸ **AY Keyboard** (panel `panel.aykeys`, settings key
`show_ay_keys`). A piano that plays an AY-3-8910, and a player for **PT3**
(ProTracker 3 / Vortex Tracker II), **VGM / VGZ** and **YM** tunes, both on
three **private** AY chips — two for a tune, one for the keyboard — rendered
by `AyPsgSynth.h`, the code the Mockingboard card renders through. It pokes
no card: it works with no card plugged, on a //c, with the machine paused,
in the browser. Developer view: the fourteen registers each chip RECEIVES,
frame by frame, decoded per channel (period, note, volume, tone/noise
gates); the notes sounding light up on the piano in their channel's colour
(A red, B green, C blue; the tune's second chip lighter, the keyboard amber).

**Files, one concern each.** `AyTimeline.h` (a tune as tick-stamped register
writes) · `Pt3Player` + `Pt3Tables` (module bytes → 14 registers a frame) ·
`AyRegisterStream` (VGM and YM readers) · `AyTuneLoader` (format by CONTENT;
`.vgz` inflated through the host; LHA-packed YM refused by name; a commented
slot for a further format) · `AyKeysVoice.h` (note ↔ period, rescaling, the
keyboard's instrument) · `AyKeysEngine` (the audio-thread side) ·
`AyKeysEditor` (the window) · `IAyKeysHost.h` (the seam). The window links
ImGui; nothing else in `aykeys/` does.

**Time is audio samples, not emulated time.** A loader renders the WHOLE
tune to an immutable `AyTimeline` on the UI thread — a PT3's pointer-chasing
never runs on the audio thread. The engine plays event *k* at device sample
`floor((tick_k − passStart) × rate / tickRate)`, recomputed from the
absolute tick, so a 50 Hz tune at 48 kHz (960 samples a frame) has no drift
whatever the emulator's speed; a loop lands on its sample, not one late
(`ay_keys`: frame edges still exact after 100 loops).

**Thread contract** (`AyKeysEngine.h`). UI → audio: COMMANDS through a
single-producer / single-consumer ring (acquire/release indices, no lock, no
allocation on the audio side), drained at the top of each buffer; every
UI-side call comes from the one UI thread. TUNES: the UI thread owns them;
a command carries a raw pointer and a generation, and a tune is freed only
after the audio thread acknowledged a LATER generation (`ackGen_`), so
never on the audio thread nor under its feet. Audio → UI: STATUS as relaxed
atomics (playing, ended, tick, 3 × 14 registers) — a frame may show two
adjacent tune frames mixed; display only. The device rate: one atomic.

**The clock** (`AyKeysVoice.h`, `Pt3Player.h`). f = clock / (16·TP) ([B] GI
AY-3-8910 data sheet). A PT3 carries no clock: POM2 assumes the Spectrum's
1 773 400 Hz — [D] Vortex Tracker II `options.dfm` @ 5be961f6 lists
"1.7734 MHz (ZX Spectrum)" and "1.75 MHz (Pentagon 128K)", and its own
`AY.pas` default is 1 750 000; [F] which one a tune was written for is not
in the file (settled by its `.vt2` `ChipFreq=` line). A YM / VGM carries its
own (YM2/YM3: the Atari ST's 2 MHz). Two choices only: **Spectrum** ("As
written" for a VGM or YM) runs the chips at the tune's clock;
**Mockingboard** runs them at the Apple bus clock of the profile being
emulated (`pom2VideoTiming(...).cpuClockHz`, never an accelerated CPU
clock) and rescales the tune's tone, noise and envelope periods by the
exact ratio, rounded. What cannot follow exactly: small periods (TP 3 →
1.73 → 2 is 2.5 semitones off), the floor at 1, the 5-bit noise (31 values
→ 18), and a buzzer's envelope-to-tone ratio (rounded separately, so it
beats). [C] An Apple II player does a cruder version: Vince Weaver's
`pt3_lib` (dos33fsprogs @ aa67034e) multiplies by 9/16 and truncates —
about 43 cents sharp on NTSC, 31 on PAL.

**PT3 player — POM2's own implementation**, from the rules as read in
[D] zxtune @ 736bf600 (LGPL-3.0) and [D] pt3_lib (0BSD / GPL-2.0-only); the
note tables copied by script from zxtune and, for 3.4+, regenerated by
pt3_lib's generator; the volume tables regenerated by [C] Ivan Roshin's
VolTableCreator (the Spectrum player's Z80 routine). Versions 3.0-3.9 and
Vortex files, the four note tables in their 3.3 / 3.4+ forms, samples,
ornaments, envelope and its slide, noise, glissando, portamento, sample /
ornament offsets, vibrato on/off, tempo. TurboSound (the 3.7 six-channel
mode and the "02TS" two-module file) is detected and named; only the first
chip plays. **Compared frame by frame** against Volutar's MIT C port of
Bulba's player on twenty real modules (2026-11-29): 16 identical; the four
others differ only where that port is wrong — a 3.3/3.4 volume-table typo
(cell [12][13]), a C precedence slip in the envelope offset, and a channel's
vibrato counters left over from the previous module (`Pt3Player.h` counts
each to the frame; the single-module re-run of EA.PT3 was not done).

**VGM / YM** ([B] vgmspec171.txt; [B] ST-Sound, the YM format author's own
loader, @ a27c2933): every other chip's VGM command is skipped by its
documented length; YM2!/YM3!/YM3b/YM5!/YM6!, interleaved or not; YM5/YM6
special effects and digidrums are NOT played and the window says so. Every
offset is bounds-checked: truncated and corrupted files are refused without
a read past the end (`ay_keys`, under ASan/UBSan).

**In POM2.** `Pom2AyKeysHost` (an `AudioSource` with the native-stereo
path: a two-chip tune left / right as on a Mockingboard, the keyboard
centred; the card's /3, 20 Hz DC blocker and 0.35 gain), registered while
the window is open and renewed each frame (a profile switch unregisters
every source). Closing the window pauses the tune; a tab hidden behind
another keeps it playing. **Keys**: while the window is focused and no text
field is active, the editor calls `ImGui::SetNextFrameWantCaptureKeyboard`,
so `main.cpp`'s gate (`KeyChord.h` `routeHostKey`) keeps the piano keys
from the Apple II and still routes F8-F12, Ctrl+Alt+F/G and Ctrl+Shift+P.
**Drops**: a dropped `.pt3/.vgm/.vgz/.ym` opens the window and loads there
(`routeAyTuneDrop`, before the recording, disk and ROM routes). Pinned by
`ay_keys`.

### SSI263 + Echo+ (Street Electronics)

`pom2::Ssi263` (`Ssi263.h/.cpp`) — Silicon Systems Inc. SSI263A
phoneme speech synth, shared chip model used by both
`EchoPlusCard` (standalone, slot ROM at `$Cs00-$Cs04`) and
`MockingboardCard` `Variant::SoundII` (chip on every A6-set address,
`$Cs40-$Cs7F` and `$CsC0-$CsFF`, register = A0-A2 — § Variant::SoundII,
A/!R wired to **VIA2**.CA1 — the second 6522, as the code and AppleWin have
it; this line said VIA1 until 2026-11-05).

**Phoneme table indexing** — `Ssi263PhonemeData.cpp`'s table is AppleWin's
`g_nPhonemeInfo[62]` byte for byte, indexed by **code − 2** (`SSI263::Play`:
code 0 is PA, the pause; code 1 maps onto entry 0 — "missing this sample");
`phonemePcmIndex` is the map (`ssi263_phoneme_map`). **FILFREQ decodes on A2
alone**, so registers 5-7 alias it (AppleWin's `default:` under
`SSI_FILFREQ`). The shared PSG synth seeds `noiseOut` from `m_rng & 1` with
`m_rng = 1`, as MAME does, so a drum hit right after a /RESET strobe keeps
its attack (`ay_noise_reset_state`). The rest of the AY agrees with a
MAME-verbatim reference: all 16 envelope shapes, the LFSR's first 1 024
outputs and its 131 071 period, tone at period 0, all 64 R7 mixer values,
the read masks byte for byte, the volume table within 1 dB, the
band-limiting budget, the stereo fold-down. History: CHANGELOG 2026-09-09
(bug hunt #16). The SSI duration/PCM path now follows AppleWin's primary
audio consumption loop, including CTL-latched frame mode. The
`EchoPlusTMS5220Card` follows MAME's VIA/PSG and C0n0 TMS5220C map. Phasor now carries both SSI263APs: A6/A5 select
primary/secondary writes in native and compatibility modes, independently
of VIA aliases. Native reads require A7=A4=0, expose D7 over floating low
bits and follow AppleWin secondary precedence when both are selected.
Native requests OR directly into the slot IRQ; compatibility routes primary
to VIA2.CA1 and secondary to VIA1.CA1. Echo+ hides access and speech IRQ
while the oscillators and audio continue. PHS v3 appends both speech
snapshots, accepts legacy v1/v2 with silent speech defaults and preflights
all section lengths before replacing live state. A warm reset is PD/RST low: CTL set, A/R
released, every other register KEPT (the data sheet; until 2026-11-29 POM2
followed AppleWin and zeroed FILFREQ and the rest — see the pin table); the
older P silicon reset quirk is not implemented. Both fixed-PCM voices share the PSG replay cursor and
are summed in mono with headroom; this does not establish physical analog
levels or stereo routing. `phasor_speech_cases.cpp` pins the decode, clock,
IRQ, reset, snapshot and future-audio contracts (routing against AppleWin
6c579da5bd94, re-read unchanged at 3f2fe6612d; reset against the data sheet).

**No usable MAME reference**: MAME has had `src/devices/sound/ssi263hle.cpp`
since commit `ba60c481b5` (2024-01-07), but it is a placeholder that maps the
64 phoneme codes onto a Votrax SC-01A and describes itself as "completely
wrong", there only to give Thayer's Quest audio. (This paragraph claimed until
2026-11-05 that no `ssi263*` file existed, "verified 2026-05-27".) The
reference is the silicon, through the SSI 263A data sheet [B] and AppleWin
`source/SSI263.cpp` [D]; POM2's chip emulation is independent code modelling
the protocol (the native voice is the one port, below).

#### Pin table (re-audited 2026-11-29)

Sources: the **SSI 263A data sheet** [B] (Silicon Systems, 8 pp., mirrored at
`downloads.reactivemicro.com/Electronics/Speech/SSI-263A Data Sheet.pdf`, with
v2 and the Programming Guide beside it); **AppleWin** [D] `SSI263.cpp`,
`SSI263Synth.cpp`; **Appletini ONE** [D] (`github.com/hasseily/appletini-one`
@ `d225b751`, GPL-3.0, Henri Asseily's FPGA card, the origin of AppleWin's new
code), whose `docs/SSI263_CAPTURE_COMPARISON.md` reports a recording of two real
SSI 263 AP chips on a Phasor rev E ([A] as reported — the WAV is not public).

| Upstream | What | Taken here? |
|---|---|---|
| AppleWin `6c579da5bd94` | Recorded-phoneme PCM path (`Update()`, `SSI263Phonemes.h`), DUR grouping, AMP truncation | **Yes — still pinned here** for the *recorded* voice. AppleWin deleted it at `3f2fe6612d`; POM2 keeps it as one of three voices. |
| `6c579da5bd94` → `3f2fe6612d` | Ack rules (writes to 0-2 and CTL=1 clear D7/IRQ; 3 with CTL=0 and 4-7 do not), CTL H→L latching DR1:DR0 (DR=00 keeps the mode, disables A/R), D7 on any read, phonemes repeating until replaced, routing (`SetSpeechIRQ`, `SetCardMode`) | **Yes** — re-read at `3f2fe6612d`, unchanged; [B] agrees where it speaks (modes "when CTL is changed from one to zero", "register address bits are ignored" on read). |
| `3f2fe6612d` (PR #1536) | Response timing as **sixteen slots** of 256 x (16-R) [x (4-D)] XCK, R live at each reload, a RATE write on a boundary feeding that reload | **Yes**, 2026-11-29 (`Ssi263::rescaleForRate`). The data sheet gives only the whole period; Appletini's `ssi263_response_timing.sv` has the same counters. Before, a DURPHON-then-RATEINF driver kept the old rate for the whole phoneme. |
| `3f2fe6612d` | A request on the very tick of an acknowledging write is dropped ("an ACK on this same cycle must not latch an interrupt") | **Not taken.** A one-cycle coincidence; it needs the request held pending across the card's sync, which none of the three host cards models. |
| `3f2fe6612d` | `ResetState(false)` on an AP: DURPHON = $C0, INFLECT = RATEINF = 0, FILFREQ = 0, CTL = 1 | **Not taken — deliberately.** [B] data sheet pin 18: PD/RST "silences audio output … without disturbing register contents"; CTL "is also set high when the PD/RST pin is brought low". Appletini `d225b751` keeps the registers too. POM2 followed AppleWin until 2026-11-29. |
| `3f2fe6612d` | `Reset()` on a Mockingboard resets an AP on Ctrl-Reset "until confirmed" (header: "TODO: Confirm that CTRL+RESET is not connected") | **Not taken.** POM2's Sound II keeps speech across Ctrl-Reset, [F]: unknown either way. POM2 used to cite `6c579da5`'s header ("not connected") for it — whose own `Reset()` reset the AP anyway. Settled by: a scope on pin 18 during Ctrl-Reset. |
| `3f2fe6612d` | `SSI263Synth` — the chip computed from its parameter ROM and the SC-02 prototype circuit | **Yes, as a third voice** (`Ssi263Native.h/.cpp`), the table read from `roms/ssi263a.bin` instead of upstream's embedded array. Not taken: its own sample clock (48 kHz then resampled; POM2 samples the reconstruction latch at the host rate), its serialised synth state (POM2 rebuilds it from the registers on a restore, as for the formant voice), the SC-01 surrogate. |
| `3f2fe6612d` | Power-on: FILFREQ = $FF (GH#1302, observed), CTL = 1, DURPHON $C0 | **Yes** (unchanged). |
| Appletini `d225b751` | 2026-10-06 capture: a DURPHON written while D7 is low does **not** restart the response counter on the real chips (D7 rose 30-40 ms after the write, not a full period) | **Not taken**, [F]: the same document says it "does not yet identify a unique counter/latch implementation", and both AppleWin and Appletini still restart. Kept as the next thing to settle. |
| MAME `ba60c481b5` | `ssi263hle.cpp` | **No** — a Votrax SC-01A placeholder by its own account. |

#### The three voices

`ssi263_voice` (Audio Mixer ▸ Speech chip voice) picks one for every SSI 263 in
the machine; the protocol is the same code for all three.

* **`native` — the chip model** (`Ssi263Native.h/.cpp`). A port of AppleWin's
  `SSI263Synth` @ `3f2fe6612d` (© 2026 Henri Asseily, GPL-2.0-or-later, from his
  GPL-3.0 Appletini ONE — both compatible with POM2's GPL-3.0): the ROM scan,
  the transition DDAs, the glottal and noise sources, five charge-transfer
  formant sections with the prototype schematic's capacitances, clocked at XCK.
  It needs the **SSI-263A parameter ROM**, `roms/ssi263a.bin`: 2048 bytes, CRC32
  `CC0A72EE`, SHA-256
  `9c3bba73319e1ed3652c85dac19874df04cbb72e62fdd63d6cbd7b34ff81f941` (the first
  512 bytes are the table, the rest zero). It is a chip dump: not in the
  repository, catalogued in `RomCatalog.h` (Degraded when absent) and in the
  fetch catalogue as **import-only** (`url` null: no source serves it yet, so
  ROM Status reads "import only (no download source yet)" and Download skips
  it — the entry is what lets an import identify the file), refused unless the
  SHA-256 matches. **Looked for again on every ROM refresh** *(2026-11-29)*:
  start-up, an import (ROM Status ▸ Import, a drop on the window), a finished
  download, Rescan — `MainWindow::romsMayHaveChanged` →
  `AudioCoordinator::refreshSsi263Voice` → `Ssi263::refreshVoice`, which
  installs the table and re-resolves `ssi263_voice` (`auto` turns native at
  once). Until then it was read once per process (`static ssiRomTried`), and
  an imported dump stayed unusable — the Mixer greyed "Chip model" — until a
  restart. Live and lock-free for the audio thread: the 512 bytes are written
  before the release-store that publishes them, never rewritten after
  (installs serialised by a mutex), and a chip whose voice turns native
  re-primes its model from the registers on its next buffer (`nativeStale_`),
  which is where it reads the table. Pinned `ssi263_rom_refresh` (a made-up
  image whose own SHA-256 is handed to the gate). The maker of the file is
  unknown [F]; two independent SSI-263P die reads (Casso, tgeczy) agree with it on
  every bit but 16 amplitude nibbles, and the real AP recording favours this
  file there (1.27 dB RMS against 3.64 dB). Appletini serves it only as text
  (`hdl/apple/ssi263_sc02_rom.mem`, 512 bytes): pad it with 1536 zero bytes.
* **`recorded`** — the 62 takes (AppleWin `6c579da5bd94`). Real chip output, but
  at one register setting each: pitch, rate, articulation and filter change
  nothing.
* **`formant`** — the older register-driven model ported from Casso
  (`Ssi263Formant.h`, constants [F]).

**Default: `native` when the ROM is present, `recorded` otherwise** (the key
absent or `auto`). The evidence: the native model is the only voice anyone has
measured against real chips — steady pitch within 0.02 Hz over 65-280 Hz, the
level of 55 sounding phonemes within 1.27 dB RMS, CTL mute and resume, HFC
suppression ([A], Appletini's capture as reported) — and AppleWin replaced its
recordings with it. Known residuals from the same capture: voiced TH much too
rich above 4 kHz, frication up to 15-17 dB too strong against vowels (before a
2026-10-07 balance change), tone that does not darken with AMP. The recordings
stay the fallback because they need nothing. POM2 measures, here, that the
native voice sounds at the data-sheet pitch XCK / (8 x (4096 - I)) to 0.1 %, and
sets its output gain [F] so a sustained AH at AMP $C matches the recording
(+0.2 dB). Clocking the model costs ~4 % of a core per speaking chip (M1); a
chip powered down, settled and done gliding (in any function — the glide runs
in all of them) stops being clocked (`kNativeDormantSamples`). On the
Cricket/Echo (untimed path) the native voice gets every store since the last
buffer, in order, at the buffer's start (`Ssi263::untimed_`; it got the end
state until the bug hunt of 2026-11-29, which lost CTL pulses); Sound II and
Phasor hand it every store at its cycle.
Pinned by `ssi263_native` (its ROM half SKIPs without the dump — allowed in
`check_ctest_skips.sh` until the dump is in `pom2_firm`).

Register layout (5 registers at $00..$04 within the chip's window):

```
$00 DURPHON  bits 7:6 = mode (00=IRQ disabled, 01=frame imm. infl.,
                              10=phon. imm. infl., 11=phon. trans. infl.)
             bits 5:0 = phoneme code (0..63; 62 defined)
$01 INFLECT  inflection value
$02 RATEINF  bits 7:4 = rate (not synthesized by the PCM model)
             bits 3:0 = inflection low
$03 CTTRAMP  bit 7    = CTL (1 = power-down/silent; 0 = run)
             bits 6:4 = articulation
             bits 3:0 = amplitude
$04 FILFREQ  filter frequency (formant 4 cutoff)
```

Reading any register returns a status byte with **bit 7 = A/!R**
(Acknowledge / not Request) — high while the chip is requesting the
next phoneme. The CPU clears A/!R by writing to one of $00..$02 (also
de-asserts IRQ). Writes to $03 (CTTRAMP) or $04 (FILFREQ) do not ack.

CTL H→L transition (power-down exit) restarts the loaded phoneme
without bumping `phonemeWriteCount`. CTL L→H clears A/!R + silences.

**Duration and PCM share one native frame count.** Reference: AppleWin
[`SSI263.cpp` at `6c579da5bd94`](https://github.com/AppleWin/AppleWin/blob/6c579da5bd9460ebf7c6051a6d635efbd1375c85/source/SSI263.cpp):
POM2 uses the primary `Update()` PCM loop for both audio and IRQ timing,
rather than the old `SSI_Output()` logging formula or the different DUR+1
debugger/full-speed fallback. If the latched function is frame mode, the
effective DUR is 3; otherwise it is the current DURPHON high two bits.

For N source samples, the native 22050 Hz output-frame count F is:

| Effective DUR | PCM operation | F |
|---|---|---|
| 0 | One source sample per frame | N |
| 1 | Skip source offsets 3, 8, 13, ... | N - floor((N+1)/5) |
| 2 | Average pairs | ceil(N/2) |
| 3 | Average groups of four | ceil(N/4) |

The DUR=1 pattern follows the literal upstream counter: skipped samples do
not increment its mod-4 read counter, so this is 5 source samples per 4
output frames, not the previously documented 4/3 ratio. AMP scaling is
truncated per source sample before integer averaging, as upstream. A final
incomplete group outputs silence. PA uses entry 0's length with zero data.

The table above is the RECORDED voice's PCM grid. The IRQ period is not:
since 2026-10-27 it is the data sheet's 4096 x (16 - R) x (4 - D) XCK periods
(frame mode D = 3), and since 2026-11-29 those are sixteen slots, each timed
with the rate live when it is loaded (pin table). Playback repeats on the
native frame grid.
Host resampling remains sample-hold; with the recorded voice (the default)
RATEINF pitch/inflection and articulation are not synthesized. A second
voice, `ssi263_voice = formant` (Mixer ▸ Speech chip voice;
`Ssi263Formant.h/.cpp`, a port of Casso's synthesiser, its constants [F]),
computes the sound from the registers: the inflection value is the pitch and
FILFREQ moves the vocal tract. The arbitrary DirectSound lead-out and
host-buffer latency are not added to guest IRQ timing. An active CPU clock
change rescales remaining cycles to preserve real time. Old snapshots keep
their stored CPU countdown/source offset; no layout change is needed.

`ssi263_phoneme_map` compares all 64 codes × 4 DUR values × frame/phoneme
functions × 3 clocks against an independent transcription of upstream's
read/average/skip loop, plus all 15 nonzero amplitudes. `ssi263_smoke` pins
the request boundary and mid-phoneme clock changes; `ssi263_speech_timeline`
checks that a future CTL frame-mode change reaches audio at its stamp.

**Silence preserves PCM position.** AMP=0 and FILFREQ=$FF suppress the
output without pausing or rewinding playback, on both the immediate and
cycle-stamped paths. This follows AppleWin's `Update()` amplitude scaling
and PCM consumption (lines 605-654 at the revision above).
`ssi263_phoneme_map` compares each silent interval against an audible twin,
including a phoneme wrap at 22.05/44.1/48 kHz. Host-card mute is separately
ramped over 5 ms and also leaves playback running.

**Mode and IRQ latches.** A CTL falling edge latches the function and IRQ
enable from DURPHON. DUR=00 disables IRQ without changing the previous
function; subsequent DURPHON writes while running do not alter these
latches. Power-on follows AppleWin's observed default DURPHON=$C0,
FILFREQ=$FF, CTL=1. The first CTL=0 starts the loaded pause and enables
requests, so a detector can await an IRQ without first writing DURPHON.

**Sound II warm reset.** POM2 assumes the Mockingboard C does not connect
the bus RESET line to SSI263 pin 18 — [F]: AppleWin `6c579da5`'s header said
so while its `Reset()` reset an AP anyway, and `3f2fe6612d` turned the claim
into a "TODO: Confirm" (pin table). Ctrl-Reset resets its VIA/AY pair
but preserves speech registers, repeat phase, D7, queued stores and the
shared audio cursor. VIA IFR/IER clear independently; a retained SSI
request does not fabricate a new CA1 edge. `SlotBus::reset(true)` invokes
`onPowerCycle()` on cold boot/boot-from-slot, resetting speech and clearing
the expansion-ROM latch; other cards default to their existing reset hook.
`ssi263_speech_timeline` compares uninterrupted audio twins at 22.05/44.1/
48 kHz across consecutive resets and a queued phoneme change, checks the
next request boundary, and verifies cold silence. This board-specific
policy does not claim Phasor SSI263P/AP or Cricket reset parity.

Phonemes repeat until replaced or powered down. A request stays asserted
until acknowledged through DURPHON/INFLECT/RATEINF (or CTL=1); INFLECT and
RATEINF acknowledgements preserve the repeat phase. Skipped complete
periods are folded with integer arithmetic rather than an unbounded loop.
The period length follows the native PCM frame count above.

With IRQ disabled, D7 status still reports completion, but Sound II's
VIA2.CA1 does not latch. To poll VIA IFR, enable SSI IRQ and leave VIA
IER.CA1 disabled. This follows AppleWin's `SetSpeechIRQ()`; the old claim
that mode 00 must set IFR.CA1 confused D7 status with the enabled output.

The SSI snapshot appends one latch byte (31 bytes, formerly 30). Sound II
uses MBS v3; Cricket/Echo uses EP v2. Readers retain MBS v1/v2 and EP v1
support: missing latches are reconstructed from the old DUR-derived policy,
and a completed legacy one-shot timer starts a new repeat period. The lost
phase/function cannot be recovered from old data. Truncated new envelopes
are rejected before any chip changes. Pinned by `ssi263_smoke`,
`ssi263_speech_timeline`, `mockingboard_smoke` and `echoplus_card_smoke`.

#### MockingboardCard Variant::SoundII

`MockingboardCard` accepts a `Variant` constructor parameter
(default `AC`). With `Variant::SoundII` an `Ssi263` is instantiated
and the speech chip select is **one address bit, A6** — AppleWin
`Mockingboard.cpp`: `bool CS_SSI263_A = (nAddr & 0x40); // SSI263 at
$Cn4x-Cn7x, $CnCx-CnFx`, register = `nAddr & 0x7`. The write ALSO
lands in the VIA that address selects, on hardware and in both
references (AppleWin: "NB. Mockingboard mode: writes to $Cn4x/SSI263
also get written to 1st 6522"; MAME: "Cn40 will write to both the VIA
and the first SSI-263 … Reads only select the VIA"). So the card
surfaces the A/C VIAs at $Cs00-$Cs0F + $Cs80-$Cs8F, speech on every
A6-set address, and reads go to the VIA alone.

The `$CsCx` window is part of that decode — the natural one for this chip,
since it acks into the VIA at $Cs80. History: CHANGELOG 2026-09-12 (bug
hunt #18).

SSI263 A/!R wires (inverted) into the **SECOND** 6522's CA1 → on each
phoneme-end edge, `advanceCycles` calls `via_[1]->setCa1NegativeEdge()`
which latches `IFR.CA1` if `PCR.0 == 0` (the AppleWin-faithful default
config used by Sound II drivers). Once the host CPU enables `IER.CA1`,
the slot IRQ asserts → music driver's IRQ handler dequeues the next
phoneme. AppleWin states the wiring twice — "SSI263's IRQ (A/!R) is
routed via the 2nd 6522's CA1 input (at $Cn80)", "2nd 6522 is used for
1st speech chip" (history: CHANGELOG 2026-09-12). MAME is no oracle here:
its Mockingboard carries a Votrax SC-01, wired to VIA1's **CB1**, a pin
POM2's VIA does not model.

Catalog key `mockingboard_c` selects this variant in Slot
Configuration; `mockingboard` keeps the vanilla A/C decode (no
SSI263, ssi_ stays null). The Mockingboard UI panel grows an
SSI263 section at the bottom only when `hasSsi263()` returns
true.

Pinned by `mockingboard_smoke::testSoundIIVariantSSI263` —
verifies no-SSI263 on the AC variant, the A6 decode (including the
$CsCx window and the VIA shadow it carries), A/!R → VIA2's IFR.CA1
(and NOT VIA1's), IER.CA1 → slot IRQ.

#### EchoPlusCard (Cricket / SSI263-class — catalog `echoplus`)

`EchoPlusCard` (`EchoPlusCard.h/.cpp`) — single-SSI263 card at
$Cs00-$Cs04, A/!R wired directly to the slot IRQ line. No 6522. The
floating bus (`openBus()`; $FF only on a standalone bus) for the rest of the
slot ROM page.

**Naming caveat** — historically labelled "Echo+" in POM2's UI and
settings, but the markadev/AppleII-RevEng audit (2026-05-28) confirms
the real Street Electronics ECHO+ used 2× AY-3-8913 + TMS5220, not the
SSI263. The SSI263-based Street Electronics product was the Cricket.
The catalog key stays `"echoplus"` for saved-settings compatibility;
the user-visible label is now "Cricket / Echo (SSI263)". See
[§ EchoPlusTMS5220Card](#echoplustms5220card) for the real Echo+ chipset.

`advanceCycles` ticks the chip and asserts slot IRQ on A/!R edge;
host writes to $00/$01/$02 release the IRQ. Pluggable in any slot via
Slot Configuration; pairs naturally with a Mockingboard A/C (slot 2 on the
fresh-install map) in another slot — the standard "MB for music, speech
card for speech" combo.

**Audio**: live. `Ssi263::fillAudio` pulls samples from the 62-phoneme
PCM blob in `Ssi263PhonemeData.cpp` (~313 KB, ported verbatim from
AppleWin `source/SSI263Phonemes.h` — LGPL → GPL3 compat), resamples
from the chip's native 22050 Hz to the host audio rate by sample-and-hold
(`resampleAccum_`), scales by the AMP register (R3[3:0]). Power-down
(CTL=1) and the `FILTER_FREQ_SILENCE` sentinel ($FF in R4) squelch
output. The audio thread reads the chip's register banks + playback
cursor under the host card's mutex. Pinned by `ssi263_smoke` test 6
(RMS > 0.005 on a real phoneme; 0.0 in both squelch paths).

**UI**: Devices ▸ Sound ▸ Echo+. Mode + IRQ enable + A/!R + power-down
state + current phoneme + duration countdown (cycles + ms) + the 5
register banks.

#### EchoPlusTMS5220Card

Street Electronics Echo+ uses a TSP5220C at `$C0n0` and one 6522 VIA,
mirrored throughout `$Cs00-$CsFF`. PB0/PB1 are BC1/BDIR, PB2 is active-low
reset, and PB3/PB4 select AY1/AY2. This replaces the former fictional direct
AY register ports. MAME reference: `a2mockingboard.cpp:210-219,307-310,
360-363,453-474,585-607`. The card is selectable as `echoplus_tms`.

`Tms5220.cpp` ports MAME's TMS5220C interpolation, chirp/noise excitation,
10-stage lattice and analog DAC clipping. The 16-byte FIFO starts at the
ninth byte and advances at 8 kHz independently of the host audio backend.
Rate control, repeat, silence and stop frames are supported. Echo+ has no
external VSM, so ROM reads float high. Command writes use MAME's immediate
host interface; physical /WS-/READY pin delay is not modeled.

Both AYs use the shared band-limited synthesis core. CPU-cycle stamps drive
sample production; AY1 is left, AY2 right, with speech centered. The bounded
PCM backlog drops its oldest samples during turbo; callbacks only consume
samples and never advance hardware. VIA and AY clocks stay at the standard
slot clock under acceleration. Mixer volume/mute settings are per slot.
Each PSG side goes through MAME's default 20 Hz speaker high-pass
(`ay::DcBlocker`, as on the Mockingboard and the Phasor); the TMS5220 output
does not. Only an AY READ drives VIA port A; any other strobe floats it high.

ETS v2 snapshots preserve FIFO bits, interpolation/filter latches, VIA state,
AY registers/generators and fractional clocks, plus a `DC` extension tail with
the PSG high-pass history, ending on the sample rate again for the session
loader (a blob without it restores a clean filter). The host
PCM queue is discarded on restore. The former ETS v1 provisional hardware map is not reconstructed.
Tests: `tms5220`, `echoplus_tms5220`, `card_snapshot_state`,
`card_snapshot_contract` and `audio_coordinator`. No physical board audio
capture or independent analog output calibration is claimed.

### Phasor (Applied Engineering)

**The cycle-stamped queue** *(2026-09-09)*. The card carries the
Mockingboard's queue (`AyRegEvent`, `queueAyEvent` on every accepted
store and every /RESET strobe, `invalidateAyTimeline` on reset, snapshot
load, a backwards jump over 1024 cycles and queue overflow) and the same
replay cursor: `liveRegs[4]` seeded from the snapshot on the first fill and
after a break, advanced by the stamped events as the cursor walks the
emulated clock one output sample at a time, trailing the producer by two
20 ms bursts. Pinned by `phasor_timeline` (channel A's volume toggled every
1000 cycles must render at the written frequency, in both modes).

Two timeline rules (bug hunt #12, CHANGELOG 2026-09-09). **The AY clock
scale is a timeline quantity**: `applyModeSwitch` syncs and stamps a
`kRegClockScale` pseudo-register; the audio thread carries
`liveClockScale`, advanced by `applyEvent`, and re-derives its per-sample
tick rate mid-buffer (`phasor_mode_scale_timeline`). **/RESET is stamped
on the falling edge only** (`ayResetHeld_[4]`, the Mockingboard's gate
verbatim) — holding PB2 low across a run of writes is legal and must not
flood `kMaxAyEvents`. The render loop bounds `pending` the way the
Mockingboard's does, dropping by *applying* so the register bank stays
coherent.

`PhasorCard` (`PhasorCard.h/.cpp`) — dual-mode successor to the
Mockingboard. 2× 6522 VIA + 4× AY-3-8913 PSG (12 voices). Same VIA +
AY hardware as Mockingboard (verbatim from `Via6522.h` + `Ay3_8910.h`,
extracted 2026-05-27 specifically so the two cards share the same VIA
timing + AY register-bank decoder).

**AY reset wiring.** PB2 drives both AY reset pins for its VIA pair in
every mode, including Mockingboard compatibility, regardless of PB3/PB4.
AppleWin `6c579da5bd94`, `Mockingboard.cpp:253,331-335`, records this hardware
correction to MAME's native-only secondary reset; see
[AppleWin #1197](https://github.com/AppleWin/AppleWin/issues/1197).
Both register banks and audio generators reset through the stamped queue.
`phasor_card_smoke` checks both VIAs, both modes and all four select masks;
`phasor_timeline` compares a compatibility reset against a native reset
after returning to native mode, with an audible secondary chip.

Address map (s = slot, slotHi = $C0+s):

```
MB mode:      A7 selects VIA1 / VIA2 over the whole $Cs00-$CsFF page
Native mode:  A4 selects VIA1, A7 selects VIA2; both set broadcasts to both
Echo+ mode:   every 16-byte window maps VIA2 (AY3 / AY4)
Other modes:  no VIA selected
$C0(8+s)0..F   Mode soft-switch (responds to BOTH reads and writes)
```

**Mode soft-switch** (AppleWin rules):
- Read OR write to `$C0(8+s)X` triggers the update — the address (not
  the data) drives the mode bits.
- `if offset & 0x8`: clear mode bits 2:0
- `mode |= offset & 0x7`
- Power-up = `PH_Mockingboard` (0). Canonical writes:
  - `$C0(8+s)8` → mode = 0 = MB compat
  - `$C0(8+s)D` → mode = 5 = Phasor native
  - `$C0(8+s)F` → mode = 7 = EchoPlus

**Chip-select decode** (native and Echo+):
```
chip_sel = (~(port_b >> 3)) & 3
  0  no AY selected      (PB3=1, PB4=1)
  1  secondary AY        (PB3=0, PB4=1)  → VIA1: AY2; VIA2: AY4
  2  primary AY          (PB3=1, PB4=0)  → VIA1: AY1; VIA2: AY3
  3  BOTH AYs broadcast  (PB3=0, PB4=0)
```

AppleWin's hardware notes at `6c579da5bd94`, `Mockingboard.cpp:237-262`,
define the native GAL behavior beyond those pins: a secondary LATCH
addresses/selects both AYs, a primary LATCH deselects secondary, and a
primary READ/WRITE also reaches a still-selected secondary. Simultaneous
reads OR the driven bytes; an undriven read floats high. Both selected
WRITE paths are deduplicated so an envelope store retriggers once per AY.
Echo+ keeps independent address latches. GAL deselection uses reserved
bit 6 of each AY latch byte, retaining PHS v1/v2 snapshot offsets. Older
blobs have no deselection bit; their next LATCH establishes the hardware
state. `phasor_card_smoke` pins the GAL, snapshot and 128 page/mode cases.

In `PH_Mockingboard` mode the chip-select bits are **ignored**: each
VIA always drives its primary AY only (AY1 / AY3), and the secondary
AYs (AY2 / AY4) stay silent — matching the real card's compat
default. This is what lets a vanilla Mockingboard music driver run
unchanged on a Phasor.

Echo+ sends the second VIA's two AYs to both speakers (AppleWin
`Mockingboard.cpp:576-584`). A routing flag shares the stamped clock event,
so MB-to-Echo transitions arrive at the audio cursor even though both modes
use a 1x clock. Host mute preserves generator, filter and event progress;
`phasor_timeline` checks muted/audible twins in all three modes, stereo
duplication and a future Echo transition.

**Clock scaling**. `clockScale() == 2` in `PH_Phasor`; 1 in MB /
EchoPlus. The audio synth multiplies the AY input clock by this
factor — same register values produce notes one octave higher in
native mode (real Phasor halves the AY divider).

**Audio synth — 4 AYs on two sides**. The `AudioSrc` replays the
cycle-stamped queue above into its own `liveRegs[4]` + `liveClockScale`
(a snapshot of the banks under the parent mutex only seeds them on the
first fill and after a timeline break), then runs the MAME-parity AY synth
loop per chip: integer tone counter + fractional accumulator (no float-aliasing
drift), 17-bit LFSR noise with prescale (clock/16/NP effective LFSR
rate), 4-flag envelope state machine (set_shape on every R13 store
including same-value re-stores). Each side divides by 6 — 2 chips × 3 channels × peak 1.0 (L = AY1+AY2,
R = AY3+AY4); the mono fold-down `0.5 × (L + R)` is the old `/12` — so a
maxed-out Phasor-native signal sits at 1.0 before the volume knob. `clockScale` multiplies the per-sample
step rate for tone / noise / envelope counters so the same register
values produce notes one octave higher in native mode (chip clock
doubles; AY periods unchanged).

In PH_Mockingboard only AY1 + AY3 receive strobes (chip-select
ignored), so the effective mix sits ~6 dB lower than a real
Mockingboard. The user compensates with the volume slider. The
alternative — a dynamic divisor — would clip when Phasor-native
software hits full amplitude across all 4 chips. Predictable
headroom wins.

Pinned: `phasor_card_smoke` — dual-VIA register layout + mirrors,
mode soft-switch decode, MB-compat routing (primary AY only),
Phasor-native chip-select PB3/PB4 decode (4 cases:
pri/sec/both/none), telemetry counters, 4-AY non-silent mix +
mute path, **clockScale ×2 pitch doubling measured by
zero-crossing** (target 2.0, observed ~2.01).

**UI**: Devices ▸ Sound ▸ Phasor. Banner with current mode (MB / Phasor
/ EchoPlus — color-coded), clock multiplier, slot IRQ, volume, the
device-select mode-switch addresses for the slot. 2 columns of VIA
telemetry (T1 counter / ACR / IFR / IER), 4 columns of AY register
banks with R0/R1/R2/R3/R4/R5/R6 channel periods + R8/R9/R10 volume
decoded for quick read. In MB-compat mode the secondary AY columns
(the panel numbers the chips 0-3, so its AY1 and AY3 — AY2/AY4 in this
section's 1-based naming) carry a "(MB-compat: silent)" tag so the user understands
why those banks stay zero even with a music driver running.

### Floppy mechanical sounds

**No crackle** — the step voice crossfades: an outgoing voice moves to a
fade slot (`retireStepVoice`, a 96-frame linear ramp) while the new one
starts, and a freshly started seek loop ramps in over the same window.
`applyLoopCrossfade` drops the head so the loop runs `[window, n)` and the
wrap lands on the frame that naturally follows the blended tail. Pinned by
`floppy_sound_crackle` (a frame-to-frame jump above twice the samples' own
largest internal step). History: CHANGELOG 2026-09-08.

`FloppySoundDevice`. Port of MAME `imagedev/floppy.cpp::
floppy_sound_device`. 20 source WAVs (10 × 5.25" + 10 × 3.5") in
`roms/floppy_samples/`, BSD-3-Clause.

**`FloppySoundSink` interface** (header-only): `DiskIICard` calls
`sound_->motor(on, withDisk)/step()` through it so smoke tests don't drag
miniaudio. `latch(inserting)` (default: `click()`) is the insert/eject
mechanism — `Sony35Drive::emitInsertClick` and, for 5.25",
`EmulationController::noteFloppyLatch` from the user mount/eject paths;
`FloppySoundDevice::latch` stays silent for a 5.25" on the bare MAME bank,
and plays a door when the optional extras are installed (below).
`ioError()` (default no-op) is fired by `SmartPortCard` on a block error;
`bump(emuCycles)` by `DiskIICard` when the head is driven past track 0.

**Optional extras** — a 5.25" door open/close and a track-0 head stop,
OpenEmulator's recordings (licence not stated), fetched into
`roms/floppy_extras/` by `tools/install_drive_extras.py`, never packaged.
`FloppySoundDevice::loadExtras`; without them both hooks are silent.

`floppy_latch_events` drives the public mount helper and all three controller
resets with distinct synthetic door recordings in both banks. An explicit
mount is audible immediately; saved-path restoration and resets do not play
the lid. Optional MAME door extras use the same controller event as Virtual ][.

**Step/seek decision** (MAME parity): `step(newTrack, emuCycles)`
measures gap in emulated CPU cycles (MAME `floppy.cpp:~1532-1540`).
Wall-clock audio frames would be wrong under disk turbo (~60×):
PROM's full phase sweep lands in one audio buffer → gap=0 → buzz.

- `gap > 50 ms` (`kSeekJoinMs`) → single-step click.
- `gap ≤ 50 ms` → seek mode: pick seek sample whose nominal cadence
  is closest (2/6/12/20 ms), pitch-scale (`pitch = nominal_ms /
  gap_ms`), loop.
- No step for `kSeekTimeoutMs` → exit, final `step_1_1`.

Floor at 1 ms gap defends `mixLoop` against `INF` rate; pitch in
[1, 2] for `SEEK_2MS`.

**Wall-clock motor-off hold-off**: turbo bumps CPU ~60× → the ~1.1 s
spin-down (`DiskIICard::motorOffCycles`: the Disk II's 556, R5 47 kΩ ×
C2 22 µF × ln 3 = 1.136 s on Apple's 050-0005-00 schematic; an IWM
host's "about 1 second", IWM spec rev 19 p. 6 — 2^23 ticks of its
7.16 MHz clock, 1.172 s, as MAME `iwm.cpp` and `IWMDevice`; none at all
when the IWM's mode bit 2 is set) becomes ~17 ms
wall-clock. Device defers audible transition by `kMotorOffHoldMs`
(default 800 ms) in **audio output frames** not cycles; fresh
`motor(true)` cancels.

**CPU ↔ audio**: mutex-guarded `std::vector<Cmd>` queue, capped at
`kMaxCommands` (4096). CPU pushes `MotorOn/MotorOff/Step/Click/Latch/
IoError/Chassis/Door/Bump`; audio thread drains at top of `fillAudioBuffer` (into a
reused `cmdScratch_`, no per-buffer allocation).

**Hook points in `DiskIICard`**: `seekPhaseW` records the step and the
NEXT phase write confirms it (`confirmLastStep` → `step(head/4)`, stamped
with the step's own cycle) — an opposing magnet within
`kStepperResponseCycles` (256) cancels it, and it never clicks;
`control()` `$C0E9` MODE_IDLE→ACTIVE → `motor(true)`;
`advanceCycles()` when `motorOffDelay` expires → `motor(false)`;
`handleSwitchAccess()` legacy 32-cyc gate immediate motor toggle.

Owned by `EmulationController` (audio shutdown drains thread).
Persisted: `floppy_sound_volume`, `floppy_sound_muted`, `floppy_sound_pan`
(5.25") and `floppy_sound_volume_35`, `floppy_sound_muted_35`,
`floppy_sound_pan_35` (3.5", defaulting to the 5.25" values). Pinned:
`floppy_sound_smoke`.

**Virtual ][ bank** *(2026-09-28)*. A second recording set, selected in the
mixer ("Drive sounds") and stored as `mechanical_sound_bank` =
`mame` | `virtual2`; absent means `auto` (the MAME bank), and quitting
leaves it absent. The files are Gerard Putter's commercial takes from
Virtual ][, kept in `roms/virtual_ii_sons/` for local listening only:
gitignored, and `deny virtual_ii_sons` so `dir roms` cannot ship them.
Playback is not the MAME seek classifier pointed at different WAVs — that
set is one revolution of the motor (`Disk Rotation`, looped), one arm take
that a phase burst does not restart (`Move arm`, joined for 120 ms),
separate lid close / open, a boot chirp on motor-on, the I/O-error grunt
on a SmartPort block failure, the matrix-printer loop while the head is
moving, and PopOn / PopOff on cold boot (the first boot of a process is
PopOn only; a later cold boot is a power cycle). 5.25" inserts stay silent
on the MAME bank unless the door extras are installed. Pinned by `virtual_ii_sound` with synthesised WAVs, so
the suite does not need the commercial files.

**Clock fan-out** *(bug hunt #10, CHANGELOG 2026-09-08)*.
`EmulationController::applyAcceleratorClock(mul)` re-derives
`emulatedCpuClockHz()` from the accelerator multiplier the chunk loop
sampled, every 4096-cycle chunk, so a TransWarp's 3.5× reaches the speaker,
the deck, both floppy banks and every card. `AudioCoordinator::restore`
puts the browser attenuation in the DEFAULT rather than the restored value,
so restore→persist is idempotent on WASM. `FloppySoundDevice` retires the
spin-up one-shot before choosing what to mix and treats a backwards cycle
stamp — a rewind — as the first step of a new timeline (a click, not a
seek buzz). Pinned in `device_clock_fanout`, `audio_coordinator`,
`floppy_sound_smoke`.

### S.A.M. 8-bit DAC (`SamCard`, `Dac8Audio`)

*(2026-10-16.)* Don't Ask Software's S.A.M. card, ported from MAME
`src/devices/bus/a2bus/a2sam.cpp` — the whole card is one line there:
`write_c0nx(...) { m_dac->write(data); }` (:44). Any write to `$C0n0-$C0nF`
latches an unsigned 8-bit DAC; no ROM, no reads, nothing in `$Cn00`/`$C800`.
The speech is computed by the S.A.M. software on the 6502 and streamed to the
port, so the card's fidelity is the write timing.

- **Level** — MAME `DAC_8BIT_R2R` (`sound/dac.h:237`): `dac_mapper_unsigned`
  maps code/256 onto `[-1, +1]` (`dac.cpp:28-33`, `:77-78`), routed at 0.5
  (`a2sam.cpp:56`): `level = 0.5 · (2·code/256 − 1)`.
- **emuCycles** — each write is stamped with the bus cycle counter plus the
  in-flight instruction's cycle (`SamCard::deviceSelectWrite`), queued, and
  rendered by `Dac8Audio` as the exact time-average of the zero-order-held
  level over each output sample's CPU-cycle span (box filter). The cursor
  follows SpeakerDevice's rules (trail by 100 ms, snap forward on a resume,
  snap back after a resynced stall). `setCpuClock` comes through the usual
  slot fan-out.
- **DC** — an idle DAC sits at code `$00` (−0.5); a first-order DC blocker
  with SpeakerDevice's pole keeps that off the mix. Tests disable it.
- **Mixer** — `AudioCoordinator::CardKind::Sam`, per-slot keys
  `sam_slotN_volume` / `_muted`, shown as "S.A.M." in the mixer.
- **Snapshot** — none on purpose: nothing a program can read back, and the
  next sample restores the level.

Pinned by `sam_card` (levels; writes at cycles 1000/1015/1030 landing in
samples 100/101/103 at 10 cycles per sample, the mid-sample average; the bus
path through a real 6502; DC decay; reset).

### Porte Parole (`PorteParoleCard`, `Mea8000`)

The `porteparole` card (slot 4 by default, `--slot 4=porteparole`) now runs
**Sébastien Pourcel's MEA8000 engine directly**, from
`third_party/porteparole-mea8000/src/Mea8000.h` at `0984c9ef`.
The imported source is unchanged, credited and GPL-2.0-or-later.
It replaces POM2's earlier MAME-derived integer synthesis. The author has
validated his engine in practice against his card; POM2's integration is
checked against that engine, with no new claim of independent hardware validation.

`Mea8000.cpp` provides a copyable adapter and binary snapshots. The core owns
all synthesis and quartz timing: 4 MHz, 480 clocks per native sample,
48 kHz output, 12-clock REQ turnaround, busy-write rejection, pitch and noise,
floating-point resonators (including decay while stopped), FM2 code 16 = 1110,
and its analogue LP4 3 kHz / HP2 120 Hz output profile. There is no additional
POM2 pitch correction, 8 ms startup wait or DAC quantisation.

`PorteParoleCard` converts CPU cycles to quartz clocks independently of the
host audio rate and linearly resamples the 48 kHz stream for the mixer.
At 48 kHz its queued PCM agrees sample for sample with the reference.
Temporary and host queues are bounded, and silence still advances the core
so that resonators settle between utterances.

The POM2 bus wrapper retains A0 register mirrors, floating bus in D0-D6
(the data sheet leaves these pins floating), no slot ROM or IRQ, and the
existing reset wiring: Ctrl-Reset leaves speech running, power resets it.
The AppleWin-specific DirectSound wrapper is not compiled.
Optional socket Z7 memory, J2 speaker pass-through and the write synchroniser
remain unmodelled.

Snapshots use `PPA` v3 / `MEA` v2: all 51 reference state fields (including
noise, output filter histories and output scheduling phase) and the quartz
conversion remainder with its CPU frequency. v2 card blobs remain readable. The host audio queue/resampler resets on load. v1 blobs from
the previous synthesis engine are rejected without changing the card; they
cannot resume speech in the new engine. The enclosing session format is unchanged.

**Timing bug hunt (2026-11-08).** The quartz accumulator retains the
undivided numerator modulo CPU Hz; adding divided clock fractions lost a
quartz clock at exact PAL/NTSC boundaries depending on instruction slicing.
Lifecycle rebasing uses the completed Memory bus counter (CPU's absolute
counter minus its instruction scratch), avoiding a skipped previous opcode
on restore/attach/power. `onTimeJump` also rebases this cursor so a CPU-only
jump does not synthesize elapsed time from the abandoned timeline.
Regression tests reproduce all three failures before the fixes.

Validation: `mea8000_upstream` runs the original 187 checks;
`porte_parole_reference` compares byte acceptance, REQ, states and exact PCM
through the adapter and card, across all frame durations, noise, STOP,
CONT, busy writes, snapshots and chunk boundaries. `porte_parole_card`
checks the slot bus, host resampling, reset, snapshots and the manual's
polling driver running on the 6502. `porte_parole_probe` remains available
for manually booting Ediciel's disk and exporting WAV output.

**Original software exercise (2026-11-08).** With the ][+ ROM, Disk II in
slot 6 and Porte Parole in slot 4, the disk's own `CLAVIERPARLE` produces
nonzero PCM for every A-Z / 0-9 key (36 separately paced keys). The text
synthesizer translates `IL FAIT BEAU` to `- I L- FAI- BAU.` and speaks it
three times (~0.92 s of chip activity per reading). The original $0300
Ediciel driver plays all four `LOGO0.R` messages. EdiLogo boots, loads the
manual's `LOGO.PARLE` procedures, runs `PARLER`, reloads the procedures,
executes `ESSAI` (square, spiral, circle; messages 1/2/4), then `PARLE 3`
and `SILENCE`, returning to its prompt. Its support binaries and bank were
copied byte for byte onto a working copy of its disk, as instructed by the
manual. The graphic editor loads and plays `BRUIT1.U` and `MUSIQUE.U` with
both P (current) and O (original). All 51 scheduled audio windows are
nonzero. Probe logs and WAVs live under `/tmp/porte-software-live/`; the
machine-readable result is `build/porteparole-software/verified-results.json`.

These are software compatibility / PCM checks; the user also confirmed the
live keyboard's letters and digits by ear. They do not establish phonetic
correctness of every message or analogue parity. PICOLO was not present in
the acquired EdiLogo disk images and is still untested. One initial GUI boot
showed an I/O error after selecting `/speed` preset `max`. A controlled MAX
boot also stalls in the Disk II ROM; normal 1x boots reach the menu.
`applyAcceleratorClock` scales device CPU Hz with the base pacing budget,
so this MAX setting overclocks the CPU relative to the Disk II bus. It is
not the disk-turbo override and is unsuitable for this loading test. The
initial I/O error itself was not reproduced identically. Release hardening
now treats the 1,000,000-cycle MAX bucket as fast-forward at the nominal
clock (times any installed accelerator), preserving the Disk II bus/CPU ratio.
`device_clock_fanout` verifies MAX under NTSC/PAL and boots an actual Disk II
PROM from a synthetic marker disk. Custom 2x/4x clock settings retain their
previous semantics. `porte_parole_probe --disk2 PATH` mounts a copied
second disk for these multi-disk exercises and logs screens before input.

**Release 1.2 hardening.** Invalid integer fields are checked before calling
upstream `LoadState`: its native exceptions cannot be caught by the standard
WASM build, where a corrupt buffered-byte count previously aborted the module.
`mea8000_snapshot_validation` exercises 26 invalid field values atomically;
the same standalone test runs in WASM CI and release builds without enabling
exceptions globally.

### Passport MIDI (`PassportMidiCard`, `Mc6840Ptm`, `Mc6850Acia`)

Catalog key `passportmidi`, slot 2 by convention (Ultima V, Master Tracks,
Passport's sequencers look there). No ROM: an MC6840 timer at `$C0n0-$C0n7`
and an MC6850 ACIA at `$C0n8-$C0n9`, both from their Motorola data sheets
([B], read 2026-11-18; the scans are in the 6800 catalogue at
alshapton.github.io/MC6800Catalogue). The card map, the 500 kHz ACIA clock
(31 250 × 16) and the 1 MHz timer clocks are MAME `a2midi.cpp` @ mame0287
([D]); RESET reaches the PTM and not the ACIA, as there.

| Taken from `a2midi.cpp` | Deliberately not |
|---|---|
| `$C0nX` decode, unused registers read 0 | `ptm_irq_w` writes `m_acia_irq` (a copy of `acia_irq_w`): a timer IRQ is dropped by the ACIA's next transition. POM2 ORs both open-drain lines. |
| ACIA at 31 250 × 16 Hz | MAME's 6850 sends at once; POM2's transmitter is timed (below). |
| PTM C1-C3 at the bus 1 MHz | The 6840's three-E-cycle sync of an external clock (a constant offset). |

**MC6840** (`Mc6840Ptm`, E clock = the slot bus's phase 0 through
`SlotBusClock`, so an accelerator does not change the tempo). A Time Out is
the first clock after zero: N+1 clocks in 16-bit mode, (L+1)(M+1) in dual
8-bit (the data sheet's Figure 10: L=4, M=3 -> 20); timer 3 has the ÷8
prescaler. Flags clear on a timer reset, on Write Timer Latches, on a Counter
Initialization, and on a counter read that FOLLOWS a status read which saw
the flag (the RS-RT sequence). Time is skipped arithmetically, not tick by
tick. [F] The gates and the O1-O3 outputs: where the card wires them is
unknown without its schematic; the gates are taken as held low, so the two
measurement modes (which count only after a gate fall) never time out.

**MC6850** (`Mc6850Acia`): the data sheet's double buffer. A byte written
with the shift register idle transfers at once ([F] the data sheet allows up
to one bit time) and TDRE comes back; the next waits in the TDR until the
frame ends — 10 bits × 32 µs = 320 µs at 8N1. Each character leaves as an
8N1 receiver (a MIDI IN) assembles it: the 7-bit formats put the parity bit
in bit 7, the 8-bit-with-parity formats put it on the receiver's stop bit,
so a 0 there is a framing error and the byte is lost. CTS/DCD wired active
([F]). Master reset drops the TDR and the shift register.

**Host side.** The card keeps every byte that finishes leaving, stamped with
its CPU cycle (`drainMidiOut`). `MainWindow::pumpMidiOut` drains it each
frame under the lock and hands it to `MidiOutputCoordinator`:
`MidiMessageAssembler` (MIDI 1.0: running status, real-time inside a
message, SysEx, system common) turns bytes into messages; `MidiFileWriter`
records them as a format-0 Standard MIDI File timed **from the cycles only**
(960 ticks a second; a recording under x4 or a frozen window keeps the
program's tempo); a sender thread plays them through `HostMidiPort` at
`anchor + cycles / clock + 30 ms`, re-anchoring when a message is more than
500 ms early or 150 ms late (fast-forward, pause). When the card disappears
or the port changes, every channel gets CC 123 + CC 120. Backends: CoreMIDI
destinations, a virtual source, and Apple's DLS synth AudioUnit on macOS;
WinMM on Windows; the ALSA sequencer on Linux when CMake finds ALSA; none in
the browser (the .mid still works). Setting `midi_out_port` (absent = the
first output listed, `none` = silence); Audio Mixer > MIDI out.

Not modelled: MIDI IN from the host (`receiveMidi` exists for tests), the
SD MIDI ][+ clone's `$C0nC/$C0nD` alias (Apple2TS answers it), the drum-sync
lines. Pinned by `passport_midi` (both chips' data-sheet numbers, a 6502
sending a Note On through slot 2 with 320 µs between bytes, the OR'd IRQ,
the assembler, the exact SMF bytes), `card_snapshot_contract`,
`slot_configuration_coordinator` and the v7 session kind `PassportMidi`.
Compiled, not run: the WinMM backend by the Windows CI job (MSVC) and the
ALSA one by the Linux quick-compile job (GCC `-Werror`), which installs
`libasound2-dev` and fails if `HostMidiPort_alsa.cpp` is absent from the
build — CMake falls back to the null backend silently when it finds no ALSA,
and that check is what keeps the fallback from passing for coverage
(first green run 2026-11-19). Only the macOS backend has been heard.

## TransWarp (Applied Engineering)

**Sampled per chunk** *(2026-09-09)*. Both frame loops
(`EmulationController::workerLoop` and `tickFrame`) budget the frame in
BASE cycles and re-read `Memory::cpuSpeedMultiplier()` (a fast slot card's
multiplier, else the CPU-socket accelerator's) under the lock at
every 4096-cycle chunk: `chunk = min(4096, ceil(remainingBase × m))`,
`doneBase += ran / m`, so a slow window that opens mid-frame slows the rest
of that frame (`transwarp_chunk_sampling`). `scaledFrameBudget()` stays for
the callers that want the frame's nominal size. **The device-clock fan-out
runs at the same granularity**: both chunk loops hand the multiplier they
sampled to `applyAcceleratorClock(mul)`, so every emuCycles consumer — the
speaker and cassette queues, both floppy-sound voices, every card's replay
cursor — converts its stamps with the clock that was live (RWTS polling
`$C0EC` opens one slow window per disk read). One `double` compare per
chunk, nothing on a machine without an accelerator. Pinned by
`accelerator_clock_chunk` (after a frame,
`emulatedCpuClockHz() == 1 022 727 × cpuSpeedMultiplier()`). History:
CHANGELOG 2026-09-09 (bug hunt #12).

**The ROM is probed through `findResource`** *(2026-09-08, bug hunt #6)*.
`TranswarpCard::loadRomFromDisk` probes `findFirstResource` over both
spellings `RomCatalog` advertises, so the card and the ROM Status panel
resolve the same file (per-user data dir, installed bundle); the catalogue
also carries the ThunderClock name `ClockCard` prefers
(`Thunderware_REV_1.3_ROM_U9.bin`). Pinned in `transwarp_card` (panel and
card must agree) and `rom_fetch`.

Catalog `transwarp`. Port of MAME `bus/a2bus/transwarp.cpp` (R. Belmont), a
3.58 MHz accelerator for the II / II+ / //e. Full notes in
`src/TranswarpCard.h`; the parts worth having in the map:

**The one structural divergence.** MAME puts a SECOND `W65C02` on the card
and has it DMA the Apple's bus for every access, because a MAME a2bus card
cannot retime the host CPU — substituting a faster processor is the only
lever it has. POM2 has the lever: the worker's per-frame budget IS the CPU
clock, so the card publishes a multiplier (`SlotPeripheral::
cpuSpeedMultiplier`, aggregated by `SlotBus`, applied per 4096-cycle chunk
by both frame loops) and the machine keeps its own
`M6502`. That is closer to the board — same program, same memory, faster
clock — and costs nothing on the hot path.

**The multipliers are exact rationals.** The card is clocked from the 7M
line: full = 7.159/2 = 3.579545 MHz, half = 7.159/4. Against the Apple's
14.31818/14 that is **3.5×** and **1.75×** exactly, not fitted decimals.

**No detection register.** The card has no slot ROM and no `$C0nX` window;
MAME's header says outright there is no way to detect it besides timing
vblanks. Everything is `$C072` / `$C074`, snooped off the bus — hence
`SlotPeripheral::snoopsBus()` / `busSnoop()`, cached by SlotBus as one
pointer so the snoop sites (`Memory::softSwitchAccess` for `$C07x`, the four
`SlotBus` window dispatchers) cost a null test on any ordinary machine.
`$C074` is the one address the card takes OFF the bus (MAME's `dma_w`
returns there, so it never reaches the paddle latch); `$C072` is watched and
passed through. That asymmetry is in the MAME source and is kept.

**Sampling.** The multiplier is read once per 4096-cycle chunk (once per
frame before 2026-09-09); the slowdown windows (`$C090-$C0FF` and
`$C100-$C7FF` → 20 µs, `$C070` → a whole PREAD) are ~20 cycles. That is
not an approximation in aggregate — sampling a duty cycle at a rate
uncorrelated with it is an unbiased estimator of it, so the average speed
converges. What it reproduces only to chunk resolution is WHERE inside a
frame the slow cycles fall; finer would put a branch on the bus hot path.

**POM2 does not need the slowdowns to keep peripherals correct**, and this is
worth being explicit about: its whole time base is CPU cycles, so a Disk II
at 3.5× spins 3.5× faster in wall-clock and the nibble pacing per CPU cycle
is unchanged — the same reason the //c Plus profile runs at 4× with a working
drive. They are modelled because they are what the board does.

**ROM shadow**, ROM-gated on `roms/ae_transwarp_1.4.bin` (4096 B, CRC32
`afe37f55`, MAME `ROM_START(warprom)`; in the ROM catalogue since
2026-09-16, when it reached RetroBIOS — downloaded like every firmware, not
tracked in the repository since 2026-10-29). The overlay is the card's
**boot firmware**, not a patched Monitor: W65C02 code with every vector at
`$F000` that tests RAM, copies itself to `$1000`, writes `$C072` to drop the
overlay, reads and checks the Apple ROM (`$F800` = `4A 08 20`) through the
language-card switches, installs an IRQ vector at `$FFE0` and boots through
the Apple's reset vector — or prints `READ ROM` / `BANK SWITCH` / `RAM MEMORY`
/ `SLOT TIMEOUT ERR`. A v1.3 dump exists (CRC32 `66e25df5`, not in MAME): the
same program $218 bytes shorter, with a 9-byte RAM test, a 16-byte copy check,
a `$DE $ED` signature test at `$FFF8` instead of the `$F800` one, and a single
`ERROR =` message. Implemented as a straight 4 KB swap in the ROM mirror
(`Memory::loadRomBytes`), free at run time, with the displaced Apple bytes
kept for the swap back. Without the dump the card accelerates and simply
never shadows.

**The card's CPU is a 65C02 on every machine** *(2026-09-17)*. POM2 runs the
card's program on the Apple's own `M6502` (the divergence above), while the
real card substitutes its own W65C02 until `$C074=3` — on an NMOS core the
firmware's `STZ $C072` (`$9C`) would never drop the overlay. So
`TranswarpCard::applyCpuSubstitute` calls `M6502::setCmosSubstitute` on
plug / reset / snapshot restore and clears it on halt and unplug.
`getCpuMode()` keeps reporting the machine's own chip (configuration — the
snapshot core check and the CPU menu use it); `effectiveCpuMode()` is what
executes, and the debugger's disassembly follows it. Pinned by
`transwarp_card` (`testCardCpuIsA65C02`, and a real ][+ ROM booting through
the v1.4 firmware in ~9.7 M cycles).

DIP switches persist as `transwarp_dsw1` / `transwarp_dsw2`. Note DSW2 bit 5
defaults to 0: **slot 6 ships at stock speed** — that is the Disk II, the one
slot AE did not trust at 3.5×. Pinned by `transwarp_card`, which drives the
card through a real `Memory` + `SlotBus` because the snoop hooks live there.

**`setRom` while the shadow is up** *(2026-09-16)*. `engageShadow()`
early-returns on `shadowing_`, so `setRom` swaps the new image into
`$F000-$FFFF` itself when already shadowing, and deliberately does NOT
re-capture `displaced_` — that holds the Apple's own F8 ROM, and
re-capturing would hand the outgoing TransWarp image back on `$C072`.

**A restore reconciles the `$F000` window** *(2026-09-08, bug hunt #9)*.
`Memory::restoreMainRam` skips every byte `writable[]` calls ROM, so
`$F000-$FFFF` is never part of a snapshot or rewind restore — it still
holds whichever ROM the last engage/release left there. The loader
therefore reads the recorded `shadowing_` flag (never derives it from
`readA2Rom_`) and calls `engageShadow()` / `releaseShadow()` on the
difference, so the window and the flag agree; otherwise the next
`engageShadow()` captures the card's own ROM as `displaced_`. Pinned in
`transwarp_card`.

## Zip Chip (CPU socket, `ZipChip`)

*(2026-10-16.)* Zip Technologies' accelerator, which replaces the 6502 in its
socket — so it is not a slot card. Ported from MAME `src/mame/apple/apple2e.cpp`,
the "4 MHz Zip Chip" CPU type of `apple2_sysconfig_accel` (:3862-3872), the
same code that runs the //c Plus's licensed built-in Zip.

**Seam.** `CpuSocketAccelerator.h` (abstract, header-only, so the dozens of
targets linking `Memory.cpp` gain no link dependency). Memory calls it on the
`$C000-$C0FF` slow path only — reads in `memReadSlowBody`, writes in
`memWrite`, both just before the soft-switch dispatch — and only while
`iieMode` with no //c profile, or on the //c Plus (`Memory::activeAccel`). The RAM fast path is
untouched (PERFORMANCE §§ 8.2/8.5). `Memory::cpuSpeedMultiplier()` = the
SlotBus (TransWarp) multiplier while a slot card runs fast, otherwise the
chip's — not their product (that gave ~14× with both fitted); the controller's three chunk
sites sample it there, so the emuCycles fan-out (`applyAcceleratorClock`)
works unchanged and the AYs/6522s stay on the stock bus clock.

**Registers** (`c000_w` :2562-2648, `c000_r` :2237-2281): `$C05A` ×4 `$5A`
unlocks, `$A5` locks, anything else (unlocked) stops; `$C05B` goes; `$C05C`
slot/speaker slow-down mask; `$C05E` bit 7 disables the delays; `$C05F` game
I/O flags. Unlocked reads: `$C058`=`$C0`, `$C059`=`$20`, `$C05A/D/F`=`$00`,
`$C05B` status, `$C05C` mask, `$C05E` STATEREG-like. **Writes always reach
the motherboard** (MAME `do_io` on each), so AN0-AN3 work locked or not; an
unlocked + fast *read* skips the annunciator (MAME's "executes from cache").

**Speed.** 4 MHz (:1315) or stock; 52 ms at 1 MHz after a masked slot's
`$C0nX` (:1565-1569), 5 ms after a speaker toggle (mask bit 0, :1914) or a
PTRIG read (game-I/O bit 6, :2044). Reset (:1527-1545): locked, mask `$E4`,
game-I/O `$40`. Delays are emuCycles deadlines against the stock clock
(`setStockClockHz`, set from `setVideoStandard`).

**Divergences (stated in `ZipChip.h`).** MAME cancels an unlock on any
intervening write; POM2 sees I/O-page writes only (watching RAM writes would
put a branch on the fast path). Boot speed defaults to fast (`zip_chip_boot_fast`; MAME's config
defaults to Standard and calls itself an approximation of the chip's own
Esc/space boot logic). `$C05D` speed select is not modelled — MAME has no case
for it, so nothing is invented.

**UI.** Devices ▸ Accelerators ▸ "Zip Chip (4 MHz, CPU socket)", key `zip_chip` (default
off), owned by `EmulationController::setZipChipInstalled`. Snapshot: a Memory
trailer section (the chip has no slot). The //c Plus seats its own instance
at every profile load (`installSocketAccelerator`): its 4 MHz is this chip,
driven by its ROM at reset, not a fixed profile budget.

Pinned by `zip_chip` (lock/unlock incl. a cancelled sequence, AN0 through
locked and unlocked accesses, the register reads, `$C05A`/`$C05B` visible in
the cycles a frame burns and in `emulatedCpuClockHz`, the slot-6 window, the
delay disable, reset, and the ][+ gate).

## FASTChip //e (CPU socket, `FastChip`)

a2heaven's FASTChip //e: a 65C02 from 0.2 to 16.6 MHz cabled into the 6502
socket. A second `CpuSocketAccelerator`, so it goes where the Zip Chip goes —
Memory's `$C0xx` slow path, nothing on the fast one. Setting `fast_chip`
(Devices ▸ Accelerators, "FASTChip //e"), start speed `fast_chip_speed` (0-40). **One
socket**: `EmulationController::setFastChipInstalled` takes the Zip Chip out
and `setZipChipInstalled` takes the FASTChip out; a hand-edited file that
asks for both gets the Zip Chip.

Registers, from the FASTChip IIe User's Guide v0.06 (a2heaven, 2017),
pp. 21-24 — the full contract is in `FastChip.h`:

- `$C06A` `$6A` ×4 unlocks, `$A6` locks (any other value locks too: the
  manual's "indefinite synchronous sequence" is not modelled).
- `$C06B` write enables the registers once unlocked; read bit 7 = present
  and enabled. The registers answer only while enabled; **the speed survives
  the lock** (4cade's `hw.accel.a` sets it and locks straight away).
- `$C06C` slot speeds (bit n = slot n fast), `$C06D` the speed — 0 off,
  1-40 the table on p. 22, 9 = 1.00 MHz = the stock clock, so the multiplier
  is MHz / 1.00 — and `$C06E`/`$C06F` the configuration index and data
  (0 speed, 1 slots, 2 speaker delay, 3 joystick delay; 4-7 kept, inert).
- Slow-downs: a slot set to normal, the speaker (delay ≠ NONE) and the
  paddles (≠ NONE) drop to 1 MHz. The manual names the settings and gives no
  durations, so POM2 uses the Zip Chip's (MAME): 52 ms after a slot access,
  5 ms after a speaker or paddle one.
- Sessions: configuration v2 kind byte 2 + the power-on speed
  (`docs/session-format.md`); the live registers ride the machine snapshot.

Pinned by `fast_chip` (the manual's routines run by the 6502; an 8.3 MHz
frame runs about 8.3 NTSC frames of 17 030 cycles; the test asserts 8× to
9× `POM2_TIMING_NTSC.cyclesPerFrame`).

## Slot bus & IRQ aggregation

`SlotBus` + `SlotPeripheral`, 8 slots. Memory routes 3 windows:

- `$C080-$C0FF` device-select (16 B/slot N at `$C080+N*16` ; slot 0
  = LC hook, 1-7 = expansion).
- `$C100-$C7FF` slot ROM (256 B/slot 1-7).
- `$C800-$CFFF` shared expansion ROM, claimed by the **first** slot to
  touch `$CnXX` while the window is unowned — and only if its card
  `takesC800()`. `$CFFF` deactivates the active slot (a card may let go on
  more, per its schematic — `SlotPeripheral::releasesC800At`: any `$CFxx` on
  the Super Serial Card, `$CFF0-$CFFF` on the Grapplers, `$CFFE-$CFFF` on the
  Liron, `$CFEF` too on the CFFA 2.0; RESET releases it only where
  `releasesC800OnReset` says so — SSC, Liron) — after that slot served the access: a read returns the
  owner's `expansionRomRead(0x7FF)`, a write reaches its
  `expansionRomWrite(0x7FF)` (MAME `c800_r`/`c800_w` in `apple2.cpp` and
  `apple2e.cpp`); only an unowned window reads the floating bus. Auto-latch
  on slot-ROM access (gated as above).

`advanceCycles()` forwards to every plugged card. Ctrl-Reset
propagates `onReset()`.

**Two open-bus rules, both corrected 2026-09-07** against
`apple2e.cpp`:

- **An unclaimed read returns the floating bus, not `$FF`.** Every
  upstream handler ends in `read_floatingbus()` — `read_slot_rom`
  (`:2970-2987`), `c080_r` (`:2883-2918`), `c800_r` (`:3137-3155`) — and
  the value a real machine puts there is whatever the video scanner just
  fetched. `Memory` installs the source at construction
  (`Memory.cpp:71`, `SlotBus::setFloatingBusSource`) and `openBus()`
  (`SlotBus.h:370`) uses it on the slow path only. A **standalone**
  `SlotBus` — a unit test that never installs a source — keeps the old
  `$FF`, which is what lets the harness note in
  [§ IWM/3.5"](#smartport-35-stack) stay true.
- **`$C800` is first-one-wins, and only a card that takes it claims it.** POM2
  was last-one-wins and let an *empty* slot latch the window, so a scan
  across `$C100-$C7FF` handed the expansion ROM to whichever slot the scan
  ended on. Upstream claims only while `m_cnxx_slot == CNXX_UNCLAIMED`
  (`apple2e.cpp:216`) and releases at `$CFFF`. `claimExpansion()`
  (`SlotBus.h:357`) is called from the read and write paths only when the
  slot's card returns true from `SlotPeripheral::takesC800()` (MAME
  `take_c800`, default false). Pinned by `slot_bus_smoke`;
  `iie_memory_smoke` was updated for the new open-bus value.

### IRQ wire-OR

`M6502::setIrqLine(sourceId, asserted)` — wire-OR. 32-bit OR'd
contributor mask: slot N (1..7) = bit N, VBL = bit 8, legacy
`setIRQ(int)` = bit 31. NMI is a single latch. Pinned:
`irq_aggregator_smoke`.

### `SlotPeripheral::assertIrq` API

Cards never poke `cpu->setIrqLine` directly. Protected
`assertIrq(bool)` debounces against `irqAsserted_` cache
(idempotent — only edges propagate), fans out via
`SlotBus::forwardSlotIrq(slot, asserted)` to whatever `IrqRouter`
Memory installed (`Memory::setCpu(cpu)` plants a closure).
`SlotBus::plug()/unplug()/clear()` auto-release pending IRQ
contribution. Pinned: `slot_peripheral_irq_smoke`.

Mockingboard keeps `cpu_` for `getCycleCountNow()` lazy-sync only;
Disk II keeps `cpu_` for sub-instruction LSS accuracy on Q6L reads.
MouseCard and SSC dropped `cpu_`.

### `/NMI` — pin 29 *(2026-11-16)*

Every slot shares one `/NMI` line ([B] Apple II Reference Manual 1979,
Table 33), wire-OR'd like `/IRQ`, but the 6502 takes an NMI on its
**falling edge** ([B] MCS6500 hardware manual), not on its level. So the
aggregation is not `/IRQ`'s per-source mask in the CPU: `SlotBus` keeps the
mask of the slots pulling the line (`forwardSlotNmi`) and calls the
`NmiRouter` — `M6502::setNMI()`, installed by `Memory::setCpu` — only when
the line goes from released to pulled. A second card joining a line already
low, or a card re-asserting, is no edge; a NMI pending in the CPU when the
line goes high still fires, as on the chip. Cards call protected
`assertNmi(bool)` (idempotent, auto-released on unplug); a snapshot load
calls `restoreNmiLevel(bool)`, which sets the level with no edge, because
the saved machine already took it — like the IRQ lines, the CPU's pending
NMI is not in the snapshot. The first user is the E-Z Color's jumper JP2;
in MAME only the TimeMaster H.O. (DIP 3) and the Excel-9 raise it
(`raise_slot_nmi` @ mame0287). Pinned by `ezcolor_card` § 7.

### Hand-written slot ROMs (`SlotRomAsm.h`)

Every page POM2 writes itself is assembled with it: `SmartPortCard`,
`ProDOSHardDiskCard`, `FujiNetCard` and `PrinterCard`, which have no dump, and
— as the fallback when their dump is not in `roms/` — `SuperSerialCard`,
`GrapplerCard`, `ClockCard` (ThunderClock), `Ccs7710Card`, `Dan2Card` and the
Disk II's own boot PROM (`DiskIIBootRom.h`). `PascalPrinterRom.h` holds the
Pascal entry points `PrinterCard` and `GrapplerCard` share.

Until 2026-08-28 the six cards of the time wrote the page as a byte list with every **address in
it computed by hand**:

```cpp
0xF0, 0x37,              // BEQ write   (+55 -> $Cn91)
0x4C, 0xC0, kSlotRomHi,  // JMP $CnC0
rom[0xFF] = 0x50;        // ProDOS driver entry offset
```

Three ways to be wrong, all of which fired: a region outgrew its budget and
overwrote its neighbour (SmartPortCard's write routine ate its own ProDOS
STATUS, which answered `$27` on a healthy bay for weeks); a region *shrank* and
left a displacement pointing past the routine it named, changing no byte a
hexdump would flag; or a displacement was simply mistyped — `BEQ +55` carried a
comment recording that somebody had already re-counted it once.

`pom2::SlotRomAsm` removes the cause rather than guarding the symptom. **An
address is never typed. It is a label, and the assembler computes the byte.**

```cpp
pom2::SlotRomAsm a(rom_, slot_, "ProDOSHardDiskCard");

a.region("entry", 0x00, 0x08)
 .jmp("boot")                       // $Cn01 = $20 falls out of the operand
 .poke(0x03, 0x00);                 // platform-mandated signature byte

a.region("driver", 0x50, 0x66)
 .emit({ 0xA5, 0x42, 0xC9, 0x01 })
 .branch(0xF0, "read")              // displacement resolved in finish()
 .label("dispStatus").jmp("status");

a.region("tail", 0xFE, pom2::kSlotRomBytes)
 .emit({ 0x03 }).byteOf("driver");  // ProDOS driver entry offset

romLayoutError_ = !a.finish();
```

| call | emits | replaces |
|---|---|---|
| `region(name, start, limit)` | nothing; opens a bounded span and defines `name` at its start | a comment claiming where a routine lives |
| `label(name)` | nothing | a hand-counted offset |
| `emit({…})` | raw bytes, bounded | the same, unbounded |
| `branch(op, label)` | opcode + displacement | `0xF0, 0x37` |
| `jmp/jsr(label)` | opcode + lo + `$Cn` | `0x4C, kStatusOff, kSlotRomHi` |
| `byteOf(label)` | one byte = the label's offset | `rom[0xFF] = kDriverOff;` |
| `poke(offset, v)` | one byte at a mandated address, inside the open region | a bare `rom[0x05] = 0x38;` |

`finish()` resolves every reference and returns false on: a region over budget,
**two regions claiming the same bytes** (the SmartPort bug in its purest form —
the previous bounded builder checked each region against its own limit and
never against the others), a branch outside the −128..+127 window, a reference
to an undefined label, a duplicate label, a poke outside the open region, or a
byte emitted with no region open. The first error is kept, with a message that
names the region; cards publish it as `romLayoutError()` and every card's smoke
test asserts it is clear.

**It is not `constexpr`, and the reason matters**: a slot page is parameterised
by the slot it is plugged into (every absolute reference carries `$Cn`) and the
slot comes from settings at runtime, so there is no constant to fold. What
TODO P1-1 actually asked for — symbolic labels, declared regions, resolved
branches, a diffable listing — is all here; the checking is at build time of
the *page*, which happens once at card construction.

**The listing.** `POM2_DUMP_SLOT_ROM=1` makes every card print its page as it
is built, which is the form you want — one file per build, diffable against the
last one:

```
; ProDOSHardDiskCard — page $C500 (illustrative: the 2026-08 layout; today's
; driver sits at $58, read $6E, write $9C, status $D0 — POM2_DUMP_SLOT_ROM=1)

driver  $050..$066  22 of 22 bytes
    $062  dispStatus:
    $050  A5 42 C9 01 F0 10 C9 02
    $058  F0 33 C9 00 F0 04 A9 01
    $060  38 60 4C C0 C5 EA

write  $08D..$0C0  43 of 51 bytes
```

The occupancy column is the point: `43 of 51` is how you see a routine
approaching its budget before it crosses. `write` used to read `47 of 47`.

`slot_rom_asm` tests the assembler itself, because a card test can only assert
its flag is clear — which a `finish()` of `return true` would also satisfy.

**Only a card that can serve `$C800` claims it — with its ROM loaded**
*(2026-09-08, bug hunt #9)*. `GrapplerCard` and `ClockCard` have a
supported ROM-less mode (the factory's "PR#n still works" Grappler
fallback; the synthetic or 256-byte ThunderClock ROM) whose
`expansionRomRead` serves `$FF` for the whole window, so their
`takesC800()` follows `romLoaded_` / `expansionRomLoaded_` (their MAME
devices answer true unconditionally) — otherwise a `PR#1` latches
`$C800-$CFFF` to slot 1 and the Liron / SmartPort / SSC / CFFA firmware
reads `$FF`. Pinned in `grappler_card_smoke` and `clock_card_smoke` (the
latter through a `makeForTest(..., probeDump=false)` seam, since a
developer's `roms/` may hold the EPROM — downloaded, no longer tracked).

## Storage

**The outgoing medium is written off the lock too** *(2026-09-08, bug hunt
#11)*. `flushOutgoingBay` (a free function in `StorageCoordinator.cpp`) runs before a mount replaces a
bay: phase 1 takes the lock and captures the dirty payload
(`prepareEjectBay`), phase 2 commits unlocked, phase 3 on failure puts the
dirty set back (`restoreBayDirty`) and the mount is refused — the same
shape and the same refusal `ejectMediaBay` has. `mountMediaBay`, `mountHdv`
and the SmartPort branch of `mountDisk35` use it; `applySmartPortPanel`
queues its ejects and runs them through `ejectMediaBay` after its critical
section. Before, `adoptImage` / `loadImage`'s own `saveDirty()` of the
image being replaced ran inside phase 2 (115-180 ms of `stateMutex` for a
dirty 32 MiB image). The Liron and SmartPort 3.5" units are covered too: their `prepareEjectBay`
declines (no block backing) and the caller takes the whole-image capture from
`prepareFlushBay` instead, with `restoreFlushBayDirty` on failure. Pinned by `storage_lock_budget`.

### Host disk tools (`pom2_disk`, `pom2_prodos`, `pom2_dos33`, `pom2_cpm`)

*(2026-11-06.)* Two kinds of tool, and the line between them is the one a
user draws: `pom2_dos33`, `pom2_prodos` and `pom2_cpm` work **inside** a disk
(files); `pom2_disk` works on the disk **itself** (make one, inspect one,
repair one). Each `main()` is a few hundred lines over a library that is
tested without it; `disk_tools_smoke` (a CMake script, so it runs on Windows)
then drives three of them — `pom2_disk`, `pom2_dos33`, `pom2_prodos` (not `pom2_cpm`) — as a user types them.

| Library | What it owns | Test |
|---|---|---|
| `DiskBuilder.*` | a formatted empty DOS 3.3 disk; the "not a startup disk" boot sector; the direct-boot disk; DOS ↔ ProDOS sector order | `disk_builder`, `disk_builder_boot` |
| `ProDOSDiskFs.*` | a ProDOS volume edited in place: format, list, read, write, remove, mkdir | `prodos_disk_fs` |
| `ProDOSImageFile.*` | the FILE around the volume: `.po`/`.hdv` blocks, 140 KB `.dsk`/`.do` DOS order, `.2mg` by its magic (ProDOS or DOS order; header and chunks kept byte for byte; the lock bit refuses writes; nibble 2IMG refused) | `prodos_image_file` |
| `ApplesoftTokenizer.*` | a text listing → the program as Applesoft stores it | `applesoft_tokenizer` |
| `AppleSingle.*` | the wrapper cc65, CiderPress and Cadius use to carry a type; a wrapper with a resource fork is refused on `put` unless `--data-fork-only` says to drop it | `apple_single`, `host_file_import` |
| `HostFileImport.*` | what a host file becomes on an Apple volume (one decision for every `put`) | `host_file_import` |
| `WozRecover.*` | a damaged WOZ made healthy, and the report of what it lost | `woz_recover` |
| `WozCompat.h` | what a WOZ says of the machine it is for | `woz_compat` |

**No Apple code, anywhere.** A "new" disk has no DOS and no ProDOS on it —
POM2 ships neither — so it is a *data* disk. Its boot sector is forty bytes
of our own that print `NOT A STARTUP DISK` through the Monitor and drop to
the `*` prompt, because the alternative is the PROM jumping into zeros. A
blank DOS 3.3 disk therefore has **528** free sectors, not the 496 of a
DOS-INITed one: tracks 1-2 hold no DOS image and are free ([B] Beneath Apple
DOS ch. 8, `B244`/`B272`: the allocator walks down to track 0 and turns back
there). VTOC `$30` is `$11`, as DOS's own INIT writes it ([B] ch. 8 `AE8E`) —
Casso writes 18.

**Direct boot** — a disk that starts a binary with no operating system. Track
0 sector 0 is a 128-byte loader; the payload follows from track 1, one sector
per memory page. The loader does not contain a sector reader: it re-enters
the boot PROM's (`$Cs5C`, through `($3E)`), one sector per call, by setting
`$26/$27` (buffer), `$3D` (sector), `$41` (track) and the terminating count at
`$0800` — what every operating system on this machine does. It steps the head
itself. Reading one sector per call is what buys it the right to choose the
ORDER: every second physical sector, so a track costs two revolutions instead
of sixteen. Window `$0900-$BFFF` (page `$08` is the loader's, `$0300` the
PROM's decode table).

- [D] The loader's bytes and the interleave are Casso's `DirectBootBuilder.cpp`
  @ 2d899adf (MIT), kept verbatim and re-assembled independently; the builder
  is POM2's.
- [C] The entry points it relies on were checked in Apple's `disk2.rom`, the
  //c's bank 0 and POM2's own `DiskIIBootRom.h`. The three end their
  recalibration differently (magnet 0 left on, or off); the loader does not
  care.
- [F] "interleave 2 is fastest" is Casso's measurement on Casso. It changes
  speed, never the result.
- **`disk_builder_boot` is the proof**: every built disk boots in the real
  machine (POM2's 6502, Memory, Disk II card and drive model), under both
  PROMs, as `.dsk`, `.po` and `.woz`, from slots 6 and 5 — with a three-track
  payload so the loader's own stepping runs, and a load address that is not
  page-aligned and is entered three bytes in. The harness lets the Autostart
  ROM find the card: jumping straight to `$Cs00` skips the ROM's reset, and
  the Monitor then prints through whatever INVFLG the RAM came up with.

**`pom2_prodos` edits in place.** `ProDOSVolume.h` builds a volume from a
folder and decodes one back; neither changes one file and leaves every other
block alone, which a disk carrying a boot block or a system the user
installed needs. Every mutator is all-or-nothing (a refused change leaves the
image byte-identical) and checks the whole volume first: an inconsistent
structure refuses the write rather than attempting it. The Technical
Reference's § B.3.1 worked example is reproduced block for block. Its second
opinion is POM2's *other* ProDOS code, in both directions.
- New files get access `$E3` ([B] TRM § 4.4.1 CREATE). Directory headers get
  `$C3` — [F], what Apple's formatter writes there is not established.
- A volume holding an entry of a storage type other than seedling / sapling /
  tree / directory (a Pascal area, say) refuses all writes: [F], the TRM does
  not say which blocks such an entry owns.

**The tokenizer follows the ROM, not Casso.** PARSE (`$D559`) was disassembled
from the local dumps and the rules taken from it ([C]): blanks dropped outside
strings, REM and DATA — and between the letters of a keyword; the table tried
in order, first match wins; `?` is PRINT; `AT` is refused only when the very
next character is `N` or `O` (so `IF A THEN` really is stored `IF AT HEN`, as
the machine does); the //e folds case. A bare line number deletes that line
and a repeated one replaces it, silently, as typing them would. A stored line
body is at most 238 bytes (INLIN cuts a typed line at 239). Casso differs on
eight of these. It reuses `ApplesoftListing`'s token table, so the two cannot
drift, and tokenize → list → tokenize is byte-identical.

**`put` decides once** (`HostFileImport.h`): an AppleSingle wrapper states the
type and wins over the name; else the name does (`HostFileTag.h`); and an
Applesoft file that is a typed listing is tokenized at the address its tag
names. An untagged `GAME.bin` is BIN with aux `$0000` — not a guessed `$2000`:
that is the pair `get` writes under that name, and guessing would relocate a
file across a round trip.

**WOZ recovery repairs the container, never the content.** Nothing is moved,
re-encoded or re-timed: a track whose record is usable keeps its bits; a track
whose bits are gone is unmapped (TMAP `$FF`), because a mapped-but-missing
track reads as something worse than a blank one; a file cut short is padded
back; a broken chunk chain falls back on the fixed positions the reference
guarantees; the CRC is recomputed. Then each track's bit stream is read as
the drive would and every standard sector's two checksums are verified. "Does
not verify" is not "is damaged": a protected track is non-standard on purpose
and the report says "no standard sector". The damaged file is never the
output. [F] flux tracks are carried over untouched and not analysed.

**`pom2_headless` as a test runner**: `--until ADDR` arms the run-control
debugger, `--cycles N` cuts the last frame slice to the budget, `--registers`
prints one line. Exit 4 = the budget ran out before the address; 5 = KIL/STP.
The flat-screen check (exit 3) applies only to an unscripted run: a program
stopped at an address need not have drawn anything.

**The paravirtual test port** (ARCH-017, `TestPortCard`): `--test-port N`
plugs a write-only card — `$C0n0` a log character (CR/LF ends the line,
stdout), `$C0n1` exit status, `$C0n2` assert (0 = fail, exit 2) — whose
reads are the floating bus, so a machine without it reads what it always
did. `--load [addr:]file` (an AppleSingle names its own address: cc65's
apple2 output) waits for the ROM to reach KEYIN `$FD1B` — after Applesoft's
cold start and any disk boot, either of which would overwrite a program
loaded at reset — writes RAM below `$C000`, and jumps to `--run` or the
first load. With the port the exit status is the program's; 4 if it never
exited. A card named by `--test-port`/`--mockingboard` takes slot 4 from
the default clock. cc65/ca65 headers in `tools/testport/`.

### Read / write matrix by format

The disk rows describe whether guest changes can be committed back to the
source image through the atomic write-back path (§ Write-back commit).
Detached session media keep changes in RAM for the next session capture;
they do not overwrite the original file. Host-folder writes materialize
host files, while cassette rows refer to explicit recording export to an
ACI/WAV destination, not modification of the loaded program tape.

| Format | Bay / backend | Read | Write back | Pinned by |
|---|---|---|---|---|
| `.dsk` / `.do` 143 360 (DOS 3.3 skew) | 5.25" `DiskImage` | ✅ | ✅ | `disk_writeback_smoke`, `dos33_save_smoke` (real DOS 3.3 SAVE) |
| `.po` 143 360 (ProDOS skew) | 5.25" `DiskImage` | ✅ | ✅ | `prodos_save_smoke` (real ProDOS 2.4.3 SAVE) |
| `.nib` 232 960 (35 × 6656) | 5.25" `DiskImage` | ✅ | ✅ | `disk_writeback_smoke` (verbatim re-save) |
| `.nib` CNib2 223 440 (35 × 6384) | 5.25" `DiskImage` | ✅ | ✅ | `disk_cnib2_smoke` (load **and** write-back: the 6656 pad must truncate back to 6384, or the next load misdetects the format) |
| `.d13` 116 480 (13-sector, 5-and-3) | 5.25" `DiskImage` | ✅ | ✅ | `d13_roundtrip_smoke` |
| `.2mg` wrapping DOS / ProDOS / nib | 5.25" `DiskImage` | ✅ | ✅ | `disk_2mg_writeback_smoke` (header + trailer preserved byte-for-byte) |
| `.woz` 5.25" (WOZ1 / WOZ2, bit cells) | 5.25" `DiskImage` | ✅ | ✅ | `woz_writeback_smoke` — dirty quarter-tracks spliced back, header CRC32 recomputed over the payload written (since 2026-11-05; it used to be zeroed) |
| `.woz` 5.25" **carrying FLUX tracks** | 5.25" `DiskImage` | ✅ | ✅ | `woz_writeback_smoke`: preserves untouched 125 ns flux positions, encodes delta bytes, grows full TRKS slots, updates the FLUX chunk offset, and honors INFO write protection |
| Raw `.po` / ProDOS-order `.2mg`, 409 600 / 819 200 bytes (400/800 KiB) | 3.5" `Disk35Image`, SmartPort/Liron or native Sony | ✅ | ✅ | `disk35_atomic_save`, `moof35_load`; 2IMG envelope preserved |
| Raw `.dsk` / `.image`, 400/800 KiB | 3.5" `Disk35Image` | ✅ | ✅ | Same raw payload and write-back as `.po`; protection follows media policy and file permissions |
| GCR `.woz` / `.moof` through SmartPort block calls | `Disk35Image::writeBlock` | ✅ | ❌ block writes; export to raw `.po` first | `woz35_load`, `moof35_load`, `disk35_flux_write`; capture preservation is a block-service restriction |
| GCR `.woz` / `.moof` through native IWM/Sony writes | `Sony35Drive` → `Disk35Image::writeFlux125ns` | ✅ | ✅ flux splicing, subject to file/container protection | `disk35_flux_write`, `sony35_write_head`; preserves timing and unrelated tracks/metadata |
| Raw/ProDOS-order `.2mg` 1 474 560 bytes (1.44 MB) | SuperDrive-mode SmartPort 3.5" unit | ✅ | ✅ | `superdrive_prodos_boot`, `moof35_load`; ordinary SmartPort/Liron and Sony units reject this geometry |
| MFM `.moof` 1.44 MB | SuperDrive-mode SmartPort 3.5" unit | ✅ | ✅ existing CRC-valid sector splices | `moof35_load`; original SWIM hardware and card CPU are not emulated |
| `.hdv` (nonempty 512-aligned payload, at most 32 MiB) | `Block512Backing` | ✅ | ✅ | `hdv_writeback_smoke` |
| ProDOS-order `.2mg` hard disk (payload at most 32 MiB) | `Block512Backing` | ✅ | ✅ | `hdv_writeback_smoke` (header + creator/comment trailer survive) |
| CFFA / IDE volumes | `CffaCard` → `Block512Backing` | ✅ | ✅ | shares the backing above |
| SmartPort units (`.po`/`.2mg`/`.hdv`) | `SmartPort*Unit` | ✅ | ✅ | `smartport_write_dispatch`, `smartport_mixed_units_smoke` |
| Host folder → ProDOS volume | `ProDOSVolume` | ✅ | ✅ | `prodos_volume_smoke` (decode → host files, collision-safe, idempotent) |
| `.wav` cassette | `CassetteDevice` | ✅ | ✅ | `cassette_wav_tail` |
| `.aci` cassette | `CassetteDevice` | ✅ | ✅ | `cassette_wav_tail` |

**Physical protection and write-back policy are separate contracts.** The
host file's read-only bit (the notch) and a container's protection flag can
protect a medium. GCR captures additionally refuse block writes while native
IWM writes can splice their flux. `setWriteBackEnabled` does not override
physical protection or turn a GCR block service into a flux writer.

`MediaWritePolicy.h` makes media writable by default;
`POM2_MEDIA_WRITE_DEFAULT=protected` disables file write-back. The way that
policy affects guest writes depends on the backend: `DiskImage` and
`Disk35Image` fold it into their protection checks, while
`Block512Backing::isWriteProtected()` tests the container and host-file flags
and permits in-memory block changes with persistence disabled. SmartPort
wrappers can impose additional policy. `media_contract` pins these deliberate
differences; do not infer guest protection from a write-back flag alone.

The HDV payload bound is 65,536 blocks of 512 bytes (32 MiB). The backing-file
read is separately capped at 64 MiB to allow bounded 2IMG headers/trailers.
These limits do not make every such payload bootable or valid ProDOS media.
A `.hdv` suffix keeps a small volume on the hard-disk route; extension and
geometry still select the loader, whose content checks determine acceptance.

### DiskImage

The 35 × 6656-byte nibble buffers live in a fixed-count vector on the heap
(STORAGE-003, 2026-11-09). On this ARM64 build the object shrinks from
253624 to 20688 bytes; copies remain deep, moves transfer the buffers.
Session memory accounting includes their capacity. A moved-from image must
be destroyed, reassigned, ejected or reloaded before inspection; `loadFile`
clears its stale dirty state before flushing. The session validator ejects
its sources after moving them, so destruction cannot flush a pending burst
through transferred buffers. Stack, copy/move/reload and session-burst
regressions cover these contracts; measurements are recorded in the
[consolidation audit](docs/audits/core-consolidation-2026-11-09.md).

**An address field routes only when its checksum checks out** *(2026-09-08,
bug hunt #5)*. `decodeNibbles` / `decodeNibbles13` check `vol ^ trk ^ sec`
first, as RWTS does (Beneath Apple DOS) and `Sony35Gcr` does on the 3.5"
side, so one bad nibble cannot send a data field into another sector on
write-back. A failing header is skipped; the sector keeps the bytes
`saveDirty` pre-filled from the file. The DE AA epilogue is deliberately not
checked (some `.nib` dumps carry non-standard ones that decode fine). Pinned
in `disk_writeback_smoke`, on an image whose sectors are all distinct — a
uniform one hides the relocation.

**WOZ quarter-tracks that share a TRK are one surface** *(2026-09-08)*.
Every real image gives a whole track two or three TMAP slots
(`fastloader.woz`: `TMAP[3] = TMAP[4] = TMAP[5] = 1`), and `loadWoz`
unpacks each slot into its own `bitStream[qt]`, so `writeFlux` mirrors
every changed cell into the aliases (same `wozQtByteOff` / bit count / size)
and drops their flux caches. FLUX slots use their own tick-accurate writer,
which mirrors all transitions to quarter-tracks sharing the same TRKS entry.
Pinned in `woz_writeback_smoke` with a shared-TRK image.

143 360-byte 5.25": `.dsk`/`.do` (DOS 3.3 skew) or `.po` (ProDOS).
Pre-nibblized into 35 × 6656-byte tracks. GCR per "Beneath Apple
DOS". Skew tables (physical → logical):

- DOS 3.3: `{0,7,14,6,13,5,12,4,11,3,10,2,9,1,8,15}`
- ProDOS:  `{0,8,1,9,2,10,3,11,4,12,5,13,6,14,7,15}`

**The extension is a hint; the content decides.** `.po` means ProDOS order
and everything else DOS order, unless the bytes say otherwise
(`detectFormat`, the "143 360-byte image" branch). Two sniffs, one per
operating system, each armed only by its own signature so neither can trip
on the other's disk:

- *ProDOS*: the volume directory key block (prev = 0, next < 280, storage
  type `$F`, a legal name) is at `$400` in a ProDOS-order file and at `$B00`
  in a DOS-order one. One matches and the other does not → that is the
  order.
- *DOS 3.3* (2026-09-07): the VTOC — track 17 sector 0 — is at `$11000` in
  **both** orders (sectors 0 and 15 are fixed points of the skew), so it can
  arm the sniff (catalog at T17, release 3, 35 × 16 × 256) but not decide
  it. The catalog chain can: sector 15 links to sector 14, which lives at
  `$11E00` in a DOS-order file and at `$11100` (ProDOS index 1) in a
  ProDOS-order one. Before this half existed a DOS 3.3 master named `.po`
  was read ProDOS-skewed and booted to a blank screen.

Pinned by `sector_order_smoke` with the real systems as the oracle: ProDOS
2.4.3 boots, SAVEs and writes back on the `.po`, its DOS-order twin and each
under the other extension, and the four de-skew to one byte-identical
volume — the only pin the write-side skew has; the DOS 3.3 master and its
ProDOS-order twin boot to the prompt under both extensions.

Write-back via `saveDirty()` (`.dsk`/`.do`/`.po`/`.nib` + `.2mg`
envelopes + `.woz`), on by default; `setWriteBackEnabled(false)` is the
process default `MediaWritePolicy.h` can flip — the user's write-protect is
the notch, below (pinned by `media_write_default`).

#### The notch — write-protect is the disk's (`MediaNotch.h`)

*(2026-09-08)* A 5.25" is write-enabled by a notch in its sleeve and
protected by a sticker over it; a 3.5" has a tab. Either way the protection
is a property of the **disk** and follows it into any drive — two disks in
one card carry two protections. History: CHANGELOG 2026-09-08.

The model now: the notch is the image file's **host read-only bit**. Every
loader already mounted a read-only file as protected (`DiskImage` and
`Disk35Image` probe with an `ofstream` open for read+write,
`Block512Backing::readImageFile` records `hostWritable`); that probe is
`pom2::mediaFileIsReadOnly` now, and `pom2::setMediaNotch(path, protect)`
sets or clears the write bits (`std::filesystem::permissions`; on Windows
that is the read-only attribute) and verifies the probe agrees. Each leaf
keeps the bit apart from its header flag (`hostReadOnly_` next to
`fileWriteProtected` / `wpHeader_`) so clearing the notch cannot un-protect
a WOZ or a locked 2IMG, and exposes `setHostWriteProtected(bool)` —
`DiskIICard::setDriveHostWriteProtected(drive, …)` per DRIVE, `Disk35Image`,
`Block512Backing` through `ProDOSBlockCard` / `SmartPortUnit` — so a flip on
a mounted disk takes effect without a remount.

`StorageCoordinator::setMediaNotch(controller, path, protect)` is the one
entry point: phase 1 the file, unlocked (that is the whole persistence — no
`state.cfg` key); phase 2 every mounted copy of that path under the lock —
any Disk II drive, the //c+ on-board 3.5" drives, block cards, every
`MountableMediaCard` bay (Liron units, the HDV card's drive 2), SmartPort units. The
paths are matched with `fs::equivalent` first, unlocked (`sameImageFile`), so
a relative Library path and an absolute CLI mount are one disk (bug hunt
2026-09-17); under the lock it is string lookups only. The five panel ticks, the Slot Config rows and the Disk
Library all call it; the checkbox is disabled on an empty drive because a
notch belongs to a disk.

**A notch flipped on a mounted block image never strands what the guest
already wrote** *(2026-09-09, bug hunt #14)*. `Block512Backing::takeWriteBack`
(and the four save-on-eject guards, `ProDOSHardDiskCard` / `CffaCard`, eject
and detach) gate the flush on `isMediumLocked()` — the 2IMG header's locked
bit alone — not on `isWriteProtected()`, while `writeBlock`/`writeByte` keep
refusing under the notch. The commit writes a temp sibling and renames,
which a chmod-read-only file accepts (`syncFileContents` opens `O_RDONLY`
for exactly this reason), and a medium protected at mount holds no dirty
block at all because writes are refused from the first access. Pinned by
`block512_notch_flush`. The same shape exists in `Disk35Image` and
`DiskImage`; `media_notch` and `media_contract` probe all three.

The per-card / per-drive `writeBackEnabled` flags survive as the **process
default** only (`MediaWritePolicy.h`, how the suite runs protected) and are
no longer a user setting. A legacy `*_writeback = false` key — the
2026-09-08-morning opt-out — is migrated once in `restoreMediaFromSettings`
(and the on-board 3.5" restore in `MainWindow.cpp`): the disk that key was
protecting gets the notch, the flag reverts, the key is rewritten `true` at
the next save; if the host refuses the chmod the old flag is kept for the
session and a warning says so. Under a protected default there is nothing
to migrate. Pinned by `media_notch`: per disk in one card, follows the disk
across drives, live through the coordinator on all three media classes,
legacy key → notch.

**A persisted path that no longer resolves is said out loud by every card
kind** *(2026-09-09, bug hunt #15)*. `restoreMediaFromSettings` gates each
mount on `is_regular_file`, and all five branches warn "persisted path not
found" (`storage_restore_missing_path`) — `persistSessionSettings` then
writes `""` over the key at quit. The commonest cause is a relative path
saved from one working directory and reloaded from another. Since 2026-10-24 (ARCH-006) every branch resolves the key through one rule,
`resolvePersistedMediaPath` (`StorageCoordinator_Persist.cpp`), which also
probes `../` and `../../` for a relative path.

**The pure half lives apart** *(2026-09-17, TODO G5-4)*.
`StorageCoordinator_Persist.cpp` holds everything that reads the bus and
writes settings without taking a lock or touching the controller — the
topology walk, `captureRebuildSnapshot`, the three `persist*` functions and
the key builders. `storage_rebuild_persist` links it and the cards only.

**`hdv_path` has one writer and one rule** *(2026-09-17, TODO G5-8)*.
`persistRebuildSettings` writes the HDV keys, and `persistSessionSettings`
(which calls it) adds nothing to them: a primary HDV card that is the
auto-provisioned one-shot slot, or no HDV card at all, leaves both drive keys
alone. History: CHANGELOG 2026-09-17 (G5-8). Pinned by `storage_coordinator`.

### Background block-image persistence

`EmulationController_Storage.cpp` polls every worker iteration, including
Stopped mode, and from `tickFrame` in the browser. Cards expose their block
backings through `SlotPeripheral::blockBackings`; vector indices remain bay
numbers, including empty SmartPort units. HDV, CFFA and SmartPort HDV/2MG
share the same policy: a batch starts about one second after pending data
is observed, with five seconds between failed automatic attempts. Existing
write protection and the process write-back default still apply. Synthesized
host-folder volumes retain their explicit synchronization policy.

`Block512Backing_WriteBack.cpp` captures bytes under the machine lock but
keeps dirty flags until success. Each changed block has a version; completion
clears only versions it actually committed. Mount generations keep an old
completion from affecting a replacement image. `BlockWriteBackExecutor`
is an injected runtime transport: desktop file work uses a separate thread
with an exception barrier and no borrowed machine pointers. In browser
builds the virtual filesystem write is inline; the existing IDBFS heartbeat
still handles IndexedDB durability.

Every captured payload has an ordered commit ticket, including the existing
explicit flush/eject paths. The full file read/modify/atomic-replace operation
waits for earlier captures outside the lock on the asynchronous paths. A
cancelled capture releases its ticket without letting successors overtake
its predecessors. Host-image transactions also share an I/O-only mutex,
so two mounts of the same image cannot lose disjoint block edits or collide
on the temporary file. An eject captures the still-dirty data too, so a failed
autosave cannot make it lose the only copy. Dirty state and failure details
remain visible in Slot Config and the HDV/SmartPort panels.

`POST /disk/sync` (no body required) captures all mounted block **image**
writes and waits outside `stateMutex`. HTTP 200 means those captures reached
the host files; newer guest writes may already be pending. HTTP 500 includes
the failing path/reason, and failed bytes remain retryable. `GET /status`
adds `block_storage`: `{slot, bay, path, state, pending, error}` with zero-based
bays and states `saved`, `pending`, `saving`, `error`, `disabled` or `manual`
(host folder). Since 2026-09-19 the same call also syncs every mounted
**floppy** (next section) and `/status` adds `floppy_storage` in the same
shape; the reply's scope reads `media_images`. Synthesized folder volumes are
still not flushed by it.
Tests: `block_autosave` and `ai_control_server_smoke` inspect host bytes while
images remain mounted, exercise error recovery, and verify the CPU state
lock remains available during a blocked synchronization.

### Background floppy persistence (`MediaAutosave.h`)

*(2026-09-19.)* Floppies follow the block policy, so anything that reads the
file while the disk is still in the drive — a test, a script checking a
SAVE, a backup — sees the guest's writes. History: CHANGELOG 2026-09-19.
This covers every whole-image medium: a Disk II's `DiskImage` (`.dsk`/`.do`/
`.po`/`.d13`/`.nib`/`.woz`, 2IMG- and MacBinary-wrapped), and a `Disk35Image`
wherever it sits — SmartPort and Liron 3.5" units, and the //c+ on-board Sony
drives.

- **When.** A guest write bumps the medium's write serial. The worker's
  `pollMediaWriteBacks` (every iteration, Stopped included; `tickFrame` in the
  browser) captures once the medium has been *quiet* for 1 s. A DOS SAVE is
  one burst of sectors and should land as one commit. Each capture also costs
  the rewind history (below), which is the other reason to wait. A failed
  commit retries after 5 s, doubling up to 60 s while it keeps failing (a
  track that no longer decodes fails until the guest rewrites it), and logs
  each distinct error once.
- **How.** `takeWriteBack` captures under `stateMutex`, with no syscall. A
  WOZ splices its dirty bits into `wozRaw` and copies it. A `.nib` copies its
  tracks. A sector image copies its dirty tracks' nibbles. The commit runs on
  one worker thread, the `MediaCommitExecutor` injected from
  `BlockWriteBackExecutor.cpp` (inline in the browser build). A sector
  format decodes there, on top of the file's current sectors. The file work
  is `DiskImage_WriteBack.cpp`.
  `saveDirty()` is the two phases run back to back, so eject, swap and
  `flushAll` share this one copy of the logic.
- **A track goes in whole or not at all** *(2026-11-05)*. A dirty track is
  written only when every one of its 16 (or 13) sectors decodes. Until then a
  track of which fifteen decoded was "saved": the fifteen were written, the
  sixteenth kept the bytes the file already had, the dirty flag was cleared
  and the log said `Saved 1 modified track(s)` — the guest read its own sector
  from memory until the next mount, when it silently became the old one. The
  commit now fails (dirty state kept, retried as above) and first writes the
  complete surface as `<image>.recovered.woz` beside the image, so the guest's
  work is on disk even if the track is never repaired
  (`DiskImage::buildWozFromSurface`: one bit-cell track per whole track, the
  10-cell sync layout the read path uses, unformatted tracks left out of the
  TMAP). The error names that file.
- **External change** *(2026-11-05)*. A mounted image is a file, and another
  program can rewrite it while it sits in the drive: a file utility, a script,
  a second emulator, a sync client. Every commit used to replace the file with
  the mount's view, and a sector format laid the guest's dirty tracks over the
  stranger's bytes — a disk made of two states. `commitMediaInOrder` now takes
  a `MediaFileStamp` (size, modification time, FNV-1a of the bytes) recorded
  at mount, and compares it with the file before writing: the file must be
  what the mount read **or** what a commit of this process left there (kept
  per path, so two drives holding one image do not take each other for
  strangers). Time and size are the cheap test; when they moved, the
  **contents** decide, so a `touch` or a restore of identical bytes is not a
  change. On a real change the file is left alone and the guest's COMPLETE
  disk goes to `<stem>.guest-<YYYYMMDD-HHMMSS><ext>`, for that commit and every
  later one of the mount — a sector image captures all 35 tracks for this
  (`PendingWriteBack::surface`), because the file may no longer serve as the
  base. Nothing is merged. The commit succeeds (`MediaCommitResult::divertedTo`),
  the medium reports state `diverted` with the sibling in `error`, the panels
  say `(saved to a copy)`, and `syncFloppyMedia` FAILS with that sentence: the
  writes are on disk, but not in the file the caller is about to read. A 3.5"
  image is stamped by contents only (its bytes may come from phase 1 of a
  two-phase mount, and no stat belongs under the machine lock). Block
  devices (HDV, 2IMG hard disks) are guarded since 2026-11-25 in two steps,
  because their commit patches dirty blocks into the file as it is and holds
  no whole volume: the commit that finds the file replaced
  (`mediaFileIsOurs`, the same mount stamp and process-wide `own` stamps)
  REFUSES and sets the mount's own token (an atomic carried by the pending
  payload: no table, no mutex); the next `takeWriteBack` — under the lock,
  no I/O — moves the mount to `<stem>.guest-<time>-<mount><ext>` (the bare
  volume, `.hdv` for a 2IMG) and carries the whole volume until a commit has
  created that copy. `saveDirty()` does both steps in one call (a quit and a
  card destructor save once) and the background save follows a refusal at
  once; a two-phase command (eject, replace) is refused once and succeeds
  when repeated. A file that is GONE is not replaced: an unplugged stick
  comes back, and the save lands when it does.
  The mount then reads `diverted`, `POST /disk/sync` fails naming the copy,
  and the settings keep the original's path. Pinned `block512_notch_flush`
  cases 5-6. The policy is Casso's (`ExternalChangePolicy.cpp` @ 2d899adf, grade
  D); the mechanism is POM2's — no directory watcher, the check is made at the
  one moment it matters.
- **Dirty state.** Kept until the commit lands. It is retired only if the
  serial did not move since the capture, so a write that races the commit is
  never cleared by it. A failure keeps everything; the panels say
  `(saving to file)` or `(save failed)`, and `(unsaved)` is kept for write-back
  off.
- **Ordering.** Eject, swap, `flushAll` and the //c+ firmware-eject queue
  commit on their own threads. Every capture takes a sequence number, and
  `commitMediaInOrder` skips an *older* capture of the same mount once a newer
  one has landed. The newest capture always carries every unconfirmed write,
  so newest-wins is exact. It is keyed per mount (a lineage id set on the
  first capture), not per file: two drives holding one image each save their
  own tracks, and a sector format's read-modify-write merges them. One mutex
  serialises every media commit.
- **Rewind.** A capture bumps `pom2::mediaWriteEpoch()` when it is taken,
  before the commit starts, so no scrub can reach back across a floppy save.
  Nibble writes still do not bump, so a rewind still undoes writes that have
  not been captured yet. The poll does not capture while a scrub owns the
  machine: a capture there would write a historical frame to the file and
  clear the ring under the user's slider. `loadMediaSnapshot` bumps the serial,
  so a commit captured before a restore cannot retire the restored dirty
  flags.
- **Host API.** `EmulationController::syncFloppyMedia` forces a capture on
  every mounted floppy and waits outside the lock. `floppyPersistence` reports
  `{slot, bay, path, state, pending, error}`. Slot 0 is the //c+ on-board Sony
  drives (bay 0 internal, bays 1-2 the two external), and a Disk II's bays are its drives.
  `~EmulationController` drains the worker.

Test: `floppy_autosave` reads the host files while the disks stay mounted. It
covers the quiet-period save (5.25" and 3.5"), a write racing a commit held
on the ordering lock, an older capture committed late, two mounts of one image,
a failure then an automatic retry, write-back off, the epoch bump, and the
controller poll plus `syncFloppyMedia` over a Disk II card and the //c+
internal drive. Mutation controls: retiring dirty state regardless of the
serial fails the racing-write case, and dropping the ordering check fails the
late-capture case.

Test: `media_external_change` pins the three 2026-11-05 rules on host files —
a file rewritten from outside is left byte for byte and the sibling holds the
guest's whole disk; later commits reuse that sibling; an identical file with a
new time, a second commit of the same mount, and two mounts of one image do
not divert; a WOZ with a bad CRC or an unreadable track record mounts
read-only with `integrityWarning()` set (below); a track with one broken data
field is refused whole, the file untouched, and the recovery WOZ reads back
the same bit stream. Mutation controls, each run once: never diverting,
trusting the time alone, accepting a partly decoded track, and forgetting the
damaged records each fail it.

**A damaged WOZ mounts read-only** *(2026-11-05)*. Three defaults changed in
`DiskImage::loadWozBytes`. A CRC32 mismatch used to REFUSE the image (MAME's
policy, `as_dsk.cpp:275-277`, grade D): one flipped byte in a META chunk made
every track unreachable. A TMAP or FLUX-index entry naming an unreadable track
record used to be skipped in silence and the image mounted WRITABLE. Both now
mount, with `fileWriteProtected` forced and the reason in
`DiskImage::integrityWarning()` (Disk II panel: "Read-only: this image is
damaged", the detail in the tooltip) — the readable tracks stay readable, and
nothing is written, because a save would stamp a valid CRC over the damage. An
all-zero TRK record is an empty one, not damage. And a save no longer leaves
the header CRC at 0: it is recomputed at commit time, off the lock, over the
payload that reaches the file (`PendingWriteBack::wozCrc`,
`DiskImage::wozCrc32`). Zero was legal ("no CRC has been calculated", WOZ 2.1
reference, grade B) and discarded the file's only integrity check at the first
guest write. 3.5" WOZ/MOOF (`Disk35Image`) still refuses a CRC mismatch —
same change owed there. Salvaging a damaged WOZ into a sound copy is done off-line, never at mount:
`pom2_disk recover` (`WozRecover.*`, § Host disk tools).

### Two-phase media mount (`MediaMount.h/.cpp`)

`stateMutex` is taken by the CPU worker for every 4096-cycle chunk **and** by
the UI thread to paint every frame. Anything slow held inside it therefore
freezes the machine and the window together — including the button that would
cancel it, because rendering that button needs the same lock.

The API shape is what kept mounts inside the lock:
`DiskIICard::insertDisk(drive, path)` flushes the outgoing medium, reads the
new file, decodes it and installs it in one call, so a caller that needed
the install serialised had to serialise the read too.

Measured on a warm cache, so these are optimistic floors:

| Operation | Cost | In PAL frames (20 ms) |
|---|---|---|
| read a 32 MB `.hdv` | 12.8 ms | 0.6 |
| write 4 MB + one `fsync` | 30.1 ms | 1.5 |
| `AtomicFileReplace` commit | two `fsync` | — |

The fix is the API shape, and it dissolves every site at once:

- **Phase 1**, unlocked — `DiskIICard::prepareDisk(path, writeBack, out, err)`
  reads and decodes into a detached `DiskImage`. Touches no card state.
- **Phase 2**, locked — `DiskIICard::installDisk(drive, std::move(prepared))`
  swaps the finished object in and re-anchors the LSS. A move plus arithmetic.

`pom2::mountDiskII()` wraps the pair so a call site is one line — which also
keeps the logic out of `MainWindow.cpp`, the god-object the file-size ratchet
is now holding still. `insertDisk(path)` stays as the inline form for the
single-threaded callers (CLI, headless, tests) where it reads better.

Two things are deliberately **not** optimised **on the Disk II 5.25" insert
path** (`DiskIICard::installDisk`; block devices and 3.5" media took the other
road — see *Eject and flush are three-phase* below):

1. **The outgoing flush stays under the lock.** If the medium being ejected has
   unsaved changes, `installDisk` still commits it inline
   (`DiskIICard::flushOutgoingForSwap`, called from `installDisk` and `insertDisk`) and still refuses the
   swap when that commit fails. Moving it out would mean either swapping before
   knowing whether the old medium could be written — losing the user's changes
   when it cannot — or handing the dirty image back for the caller to commit,
   which loses them if the caller drops it. Latency is worth less than the only
   copy of somebody's disk. A clean medium takes the fully unlocked path;
   since floppies autosave (2026-09-19) a dirty one is a medium the guest wrote
   in the last second, or whose autosave failed.
2. **Same-file re-insert degrades to the inline cost.** Phase 1 reads *before*
   phase 2 flushes, so re-inserting a file the guest has written to would
   install pre-flush bytes and roll the writes back. `installDisk` detects the
   collision (`Block512Backing::sameFile` — the same FILE, not the same
   spelling — dirty or not, because the autosave can clear the flag between the
   phases; bug hunt 2026-09-29), flushes, then re-reads under the lock.
   Correctness first; the case is re-inserting the disk already in the drive.

#### Eject and flush are three-phase *(2026-09-07)*

Mounting was two-phase from the start; ejecting was not, and an eject writes
the file the user cares about. It now has the same shape, one phase longer
because a failure has to be undoable:

* **Phase 1, locked** — `MountableMediaCard::prepareEjectBay(bay, out, err)`
  / `prepareFlushBay` (`MountableMediaCard.h`) *capture* the
  payload: the dirty-block set as a `Block512Backing::PendingWriteBack` (block bays) or
  the whole image as a `PendingBayFlush` (3.5" bays). Opt-in by design — a card that does not
  override them returns false with an EMPTY payload and the caller falls back
  to the inline form. Implemented by `SmartPortCard`, `ProDOSBlockCard`, `ProDOSHardDiskCard`,
  `LironCard` and `Dan2Card` (forwarding to its two SD images).
* **Phase 2, unlocked** — `Block512Backing::commitWriteBack` writes and
  `fsync`s. This is where the 800 KB / 32 MB and the `fsync` live, off the
  machine lock.
* **Phase 3, locked again** — re-resolve the card from the SlotBus (it may have
  been unplugged while the lock was open) and
  either retire the bay or, on failure, put the medium back:
  `DiskIICard::restoreEjected`, `restoreFlushBayDirty`. **A failed commit leaves
  the disk loaded and dirty**, so a retry loses nothing — it used to only log a
  line about a disk that was already gone.
* **Phase 0, unlocked — the capture's buffer** *(2026-11-01)*. Phase 1's
  capture copies the dirty blocks into `PendingWriteBack::dirtyBytes`, and
  the cost of that copy was never the memcpy: it was the page faults of the
  fresh vector it landed in. After a volume copy or a format most of a
  32 MiB HDV is dirty, so that is 30 MiB of first-touched pages with
  `stateMutex` held — 3-5 ms on a desktop, **33 ms on a CI virtual machine**
  (`storage_lock_budget` D went red on the first run of the 2026-11-01
  hunts). `pom2::prefaultCaptureBuffer(ctrl, slot, bay)` (`MediaMount.h`)
  reads `MediaBayInfo::unsavedBlocks` under a short lock, then sizes and
  **touches** a buffer with none held (1 MiB of slack for blocks the guest
  dirties meanwhile); the driver puts it in `pending.dirtyBytes` before
  phase 1 and `Block512Backing::takeWriteBack(scratch)` captures into it —
  a shrink frees and faults nothing, and contiguous runs copy as one
  memcpy. Too small or absent, the capture grows it, the old cost for the
  rare case. `prefaultCaptureBuffers(ctrl)` does it for every dirty bay at
  once for `ejectAllMedia`'s single locked walk. The autosave
  (`pollWriteBack`, on the CPU worker) still captures into a fresh vector:
  it has no unlocked phase to prepare one in. Pinned by
  `two_phase_block_mount` (the payload IS the handed-in storage) and the
  32 MiB case of `storage_lock_budget`.
* **The drive is reserved while the payload lives** *(2026-09-16)*. Nothing
  stops another thread (the AI control server) from mounting into the drive
  between phases 1 and 3, and then a failed commit had nowhere to go and the
  caller dropped the writes. `DiskIICard::takeEjectWriteBack` returns a
  `shared_ptr` and keeps a `weak_ptr`; `Block512Backing::takeDetachWriteBack`
  (used by every `detachImage` / Liron capture) puts a token in the payload.
  While either is alive, installs and adopts into that drive are refused with
  "still being saved — retry". So a caller must drop its payload before it
  mounts into the same drive; `restoreEjected` releases the Disk II one
  itself. The autosave capture (`takeWriteBack`) reserves nothing — it keeps
  the dirty flags until the file lands, so an adopt's own flush covers it.

Drivers, all in `StorageCoordinator.cpp`: `flushOutgoingBay` (before a
mount), `mountBlockBytes` (the host-folder mount's outgoing image),
`ejectMediaBay`, `setMediaBayType`, `ejectAllMedia` (the last inline holdout,
converted the same day) and `flushAll` (its Liron capture). The **firmware** 3.5" eject cannot block at all,
so it hands the payload to `EmulationController::WriteBackQueue`
(`EmulationController.h`, its `Disk35WriteBack` thread spawned in
`EmulationController.cpp`) and `Sony35Drive::ejectPending_`
holds the mechanical eject until the sink reports the
file landed. The host eject (`EmulationController::eject35`) drains the
queue first when that flag is up: the medium it would find is already clean,
and dropping it left a failing queued commit nothing to restore
(`disk35_eject_pending`). `drainDeferredWriteBacks()` is called before the settings are
written at quit, so the queue cannot outlive the process.

One caller keeps the old inline form on purpose: the profile-switch remount in
`pom2::switchProfile` (`ProfileSwitch.cpp`, called from `MainWindow_Slots.cpp`), where the SlotBus rebuild and the remounts must be one
atomic step against the AI server's handlers. The stall is invisible there —
the CPU worker is already stopped and a cold boot follows.

Pinned by `two_phase_mount`. Its case 3 discriminates on what the *guest*
would see — step the head to another track, write there, flush, and check
that track 0 still carries the first burst (a stale mounted image writes its
whole self back and reverts track 0); the obvious assertions (the file
changed, no unsaved changes) pass either way. Verified falsifiable with the
collision check forced to `false`.

#### The block-device half (HDV / 2IMG), converted 2026-08-22

`Block512Backing::loadImage` was 131 lines doing four things: flush the
outgoing medium, read the file, parse the 2IMG container, adopt the result. It
is now split at the seam that matters —

* `readImageFile(path, PreparedImage&, error)` — **static**, because it touches
  no object state at all: open, size gates, read, and the host-writability
  probe (a syscall, so it belongs on this side). Runs with no lock held.
* `adoptImage(PreparedImage&&)` — flush, parse, adopt. Under the lock, and it
  makes **no syscalls** but one: everything it needs is in the struct. The
  exception is a same-file remount — `sameFile` (two stats) and, on a match, a
  re-read under the lock, dirty or not, because the block autosave can clear the
  dirty set between the phases (`Block512Backing::adoptImage`).

`ProDOSBlockCard` and `SmartPortUnit` each carry a matching `adoptImage`;
`CffaCard`, `ProDOSHardDiskCard` and `SmartPortHdvUnit` forward it to their
`Block512Backing` in one line each. `SmartPortUnit`'s default returns false —
a 3.5" unit has no block backing, and a stub would be a worse abstraction than
letting `pom2::mountSmartPortUnit` fall back to the inline path.

**The trap, for whoever touches this next.** `loadImageFromBytes` was already
on the interface and looks exactly like a ready-made phase 2. It is not. It is
for **synthesised** volumes: it skips the 2IMG header parse, forces `synth_`,
and ties `supportsWriteBack_` to it. Route a real `.hdv`/`.2mg` through it and
the container's 64-byte header becomes block data, while write-protect and
write-back go quietly wrong. `two_phase_block_mount` case 2 exists to fail
loudly if anyone "simplifies" back onto it — verified by doing exactly that.

**What it bought, measured on a 32 MiB image:**

| | before | after |
|---|---|---|
| held under `stateMutex` | 25.8 ms | **0.0 ms** |
| unlocked read | — | 13.5 ms |
| inline `loadImage` total | 25.8 ms | 13.4 ms |

The locked half reaching zero is not rounding: after the parse, a raw `.hdv`
(no container, payload is the whole file) **moves** the buffer phase 1 already
allocated instead of copying it — a memcpy of the medium becomes a pointer
swap. A 2IMG still copies, because its payload starts 64 bytes in and moving
then shifting would be the same memcpy wearing a different hat.

The inline path halving is a side effect of the same change, and it is free:
the CLI, the tests and the profile-switch remount all go through `adoptPrepared`
too.

#### How a media write-back commits (`AtomicFileReplace.h`)

Every write-back path — `DiskImage`, `Disk35Image`, `Block512Backing`,
`ProDOSVolume`, plus `Settings`, `PrinterHistory`, `CassetteDevice` and the
ImageWriter exports (`ImageWriterPdf.cpp`, through `writeFileAtomic`) —
writes a **sibling temp file** in the same directory ⇒ same filesystem ⇒ the
rename cannot fail cross-device, carries the original's permissions onto it,
then commits through `pom2::replaceFileAtomic`.

The temp name is **unique per process and per call** (`tempSiblingPath`,
`AtomicFileReplace.h`): `<path>.<pid>-<counter>.pom2tmp`. A fixed
`<target>.tmp` meant two POM2 instances on one `$HOME` — or one instance
writing the same image twice — truncated each other's in-flight write and
published a file made of both. `prepareTempPath` still runs on the result:
a name being unlikely is not the same as a path being safe. `replaceFileAtomic`
also **follows** a symlinked target rather than replacing the link. Never `trunc` the user's own file: an ENOSPC /
removable-media / network-share failure part-way through would leave the
ONLY copy of the disk truncated, since the rest of it lives in RAM.

**No fixed temp name remains**: `SnapshotWriter`'s file-backed constructor
uses `tempSiblingPath` too, so its debris is swept with everyone else's.
Pinned in `snapshot_io_smoke`. History: CHANGELOG 2026-09-08 (bug hunt #9).

`replaceFileAtomic` is where **durability** lives, not just atomicity
(2026-08-14). A rename is atomic for a *reader*; it promises nothing about a
power cut. So the helper: (1) `fsync`s the temp file's contents **before**
the rename publishes them — otherwise the directory entry can reach the
journal while the data blocks are still in page cache, and the user finds a
0-byte file where their disk image was; (2) renames (Windows:
`MoveFileExW` + `MOVEFILE_WRITE_THROUGH`); (3) `fsync`s the parent directory
so the rename itself survives, best-effort because plenty of filesystems
refuse that and none of those refusals invalidate step 1.

Failure policy: a real I/O error (EIO/ENOSPC) fails the save so the caller
keeps its dirty state and the user can retry; a filesystem that merely
*cannot* honour the flush (EINVAL/EOPNOTSUPP — network mounts, Emscripten's
MEMFS) reports success, because failing every save over a missing guarantee
is worse than saving without it. Pinned by `atomic_file_replace`.

**Debris from a crashed write is swept** *(2026-09-07)*. The per-process temp
name is what makes the write safe, and it is also what makes the leftovers
unrecognisable: a POM2 killed mid-write leaves `<target>.<pid>-<n>.pom2tmp`
next to the user's disk image for ever, and inside a **served ProDOS folder**
that file is scanned into the next volume as a guest-visible file.
`sweepStaleTempSiblings` (`AtomicFileReplace.h`) removes them: the
config directory once at startup (`main.cpp`) and an image's own directory
on mount (`sweepMountDirDebris`, `StorageCoordinator.cpp`). `*.pom2tmp` is
also in `.gitignore` and in the manifest's `denyglob`, so debris can reach
neither the repo nor a package.

**The temp file sits next to the REAL file** *(2026-09-16)*.
`tempSiblingPath` resolves the target through `resolveReplaceTarget` first,
so an image symlinked onto another volume never fails its commit with
`cross_device_link`. Pinned in `atomic_file_replace` by the rule itself (the
temp's directory is the target's).

**One image, one drive** *(2026-09-16, bug hunt)*. The helpers in
`MediaMount.cpp` refuse to mount a file that another drive or bay already
holds (`refusedAsSecondMount`, compared with `fs::equivalent`, so a relative
path, an absolute one and a symlink are the same file). Two mounted copies
each write their own view back and the file becomes a volume neither held.
Re-inserting a disk into its own drive is allowed. The AI control server
drives `prepareDisk` / `installDisk` itself and asks the same question
through the public `pom2::imageMountedElsewhere` (409 Conflict). The inline
restore paths (`restoreMediaFromSettings`, the profile-switch
`restoreRebuildSnapshot`) cannot refuse a load half-way, so they run
`pom2::dropDuplicateMounts` afterwards: the first holder in slot order keeps
the image, the others are emptied and a warning says so. The //c+ on-board
3.5" drives are off the bus and not covered there. Pinned in
`storage_coordinator` and `ai_control_server_smoke`.

**One folder, one bay** *(2026-11-06, bug hunt 2026-11-01 round 2, MED-1)*.
The same rule for a host directory served as a synthesised ProDOS volume:
`StorageCoordinator::mountBlockBytes` asks
`pom2::hostFolderMountedElsewhereAt` before it flushes anything, and refuses
a folder another bay already serves. Two bays on one tree each kept their own
snapshot, so every flush saw the other's output as host-newer and copied it to
`.pom2-conflicts/` for ever. The comparison is on the DIRECTORY, through the
new `MediaBayInfo::hostFolder` that the four block-backed cards fill in
(`fs::equivalent`: `/work` and `/work/` are one folder), never on the bay's
label `"[host folder] /work"`, which `sameImageFile` would compare as a
string. A bay may take its own folder back (the re-mount above). Behind the
refusal, `Block512Backing::commitWriteBack` now takes `imageCommitMutex` on
the synth branch too: two decodes of one tree used to interleave their file
writes, with the losing blocks already retired clean. Pinned in
`storage_coordinator` (§ "One folder, one bay").

**A notch cannot be undone by a commit** *(2026-09-16)*. A rename replaces
the inode, so every media commit copies the image's mode onto its temp
file. The three media writers used to read that mode before writing the
payload, so a notch set during a 32 MiB autosave was reverted by the rename.
`replaceMediaFileAtomic` (`AtomicFileReplace.h`) reads it at the rename,
under `mediaPermissionMutex()` (`MediaNotch.h`), which `setMediaNotch` takes
too. In-process only. Pinned in `atomic_file_replace`.

**A commit bumps the media epoch** *(2026-09-16, bug hunt)*. Every
`DiskImage::takeWriteBack` capture — WOZ included, so every save path and the
autosave — calls `pom2::noteMediaWrite()` (in `DiskImage::takeWriteBack`). A nibble
write in memory still does not — the ring captures it and a rewind is meant
to undo it — but a rewind across the commit restored old tracks with their
dirty flags clear and the file ended up mixing two timelines. Since 2026-09-19 the floppy autosave commits mid-session on every
platform. Pinned in `rewind_disk_write`.

### Format detection

`detectFormat()` + `enum ImageKind`. `loadFile(path)` slurps once,
dispatches by content. Order: MacBinary strip → 2IMG envelope → WOZ
magic → 35×6656 NIB → 35×6384 CNib2 → 116 480-byte 13-sector → 143 360-byte sector. Unknown
→ false + specific `lastError`.

- **Skew sniff** (143 360 branch): validates ProDOS vol-dir key
  block at `file[0x400]` (`.po`) vs `file[0xB00]` (`.dsk`),
  overrides extension when only the other position fits. Predicate:
  `prev=0`, plausible `next`, storage_type `$F`, name chars in
  `A-Z 0-9 .`.
- **2IMG**: 64 B header → format byte (0=DOS, 1=ProDOS, 2=NIB),
  flags (bit 31 = locked/WP, bit 8 = vol# in bits 0-7 valid; bit 0 counts as WP only while bit 8 is clear — `TwoImg.h`), dataOffset,
  dataLength. Raw header + trailer captured into
  `twoImgHeaderRaw`/`twoImgTrailerRaw`; `saveDirty()` re-emits
  both so envelope stays byte-identical.
- **MacBinary** 128 B prefix stripped (AppleWin predicate: `b[0]==0`,
  name length [1..63], terminator + reserved zeros) — only when stripping
  turns an unrecognised length into a recognised one or exposes 2IMG/WOZ
  magic, because ordinary images match the predicate by chance
  (`DiskImage::detectFormat`).
- **CNib2** (35×6384): pad to 6656/track on load with `$FF` (sync),
  truncate to 6384 on save.
- **Volume number**: per-image (2IMG flags or default $FE), threaded
  through `nibblizeTrack(track, sectors, vol, skew)`.

Pinned: `disk_image_smoke`, `disk_skew_sniff_smoke`, `disk_2mg_smoke`,
`disk_2mg_writeback_smoke`, `disk_macbinary_smoke`, `disk_cnib2_smoke`,
`disk_refuse_smoke`.

`classifyDiskForSlot` (`DiskImage.*` — `DiskSlotClass` =
`Floppy525/Sony35/Hdv`) picks the controller for the positional-disk CLI,
the kiosk scan and the **drag-and-drop autoboot**. `.hdv` is HDV at any
512-aligned size. `.dsk`/`.image` at exactly 819200 are Sony 3.5", not
5.25" — `Disk35Image` takes a bare 800K payload under those names too.

**`.2mg` is classified by PARSING the header, never by the file size**
(`read2mgPayloadLength` — magic + `dataOff`/`dataLen` at bytes 24/28,
validated against the real file length). The envelope allows an arbitrary
data offset and a comment/creator trailer, which is what `Block512Backing`
has always parsed; size arithmetic refused ordinary CiderPress output
outright. Payload 143360/232960/223440 → 5.25", 819200 → 3.5", any other
512-multiple → HDV. A file that is not a readable 2IMG falls back to the
old size heuristics, so a malformed envelope degrades instead of breaking.
Pinned: `cli_kiosk`.

The Disk Library's own `accept525/accept35/acceptHdv`
(`DiskLibrary_ImGui.cpp`) mirror these rules exactly — **except** for
`.2mg`, where they keep cheap size rules on purpose: they filter every file
of a directory scan and cannot afford to open each one.

`insertAndBootImage` (`MainWindow.*`) is the single mount+boot entry point
behind all three. It auto-plugs a controller when the config lacks one —
`ensureHdvCardForBoot()` / `ensureSmartPortCardForBoot()`, both
session-local and never persisted — and it **honours `bootFromSlot`'s
`bool`**: that call degrades to a plain cold boot when the card carries no
`$Cn01/03/05` JSR-dispatch trio, so reporting "booted" without checking it
was a lie the user saw as a BASIC prompt. A drop with no main ROM loaded is
refused up front for the same reason.

### 13-sector (5-and-3, pre-DOS-3.3)

DOS 3.1/3.2/3.2.1: 13 sectors/track × 5-and-3 GCR. Image = 35×13×256
= **116480 B**. `detectFormat` maps that size → `Dos32_13` (always
DOS order); `loadSectorImageFromBuffer` calls `nibblizeTrack13` and
sets `sectorsPerTrack_=13` (`is13Sector()`).

Codec = verbatim MAME `formats/ap2_dsk.cpp` `a2_13sect_format`:
`nibblizeTrack13/writeDataField13` (encode, `kTranslate5[32]`, addr
prologue `D5 AA B5`, data prologue `D5 AA AD`, 411-nibble data) +
`decodeNibbles13/kUntranslate5` (write-back). Physical interleave
`sector = (i*10)%13`. Pinned **byte-for-byte round-trip**:
`d13_roundtrip_smoke`.

**Boot wiring**: `DiskIICard` serves 341-0009 boot PROM
(`roms/disk2_13.rom`) at `$Cn00` while a 13s disk is mounted
(`serving13_ = any 13s && bootRom13Loaded`). 13-sector disks
**force the bit-level LSS** — the 341-0009 read loop is tighter
than the legacy 32-cycle gate. The **read sequencer stays the 16-sector
one** — Apple's P6 (341-0028) when `diskii_p6.rom` is loaded, else POM2's
own (`ownSequencerStep`); the LSS is encoding-agnostic, 5-and-3 decode is
software (boot PROM + DOS 3.2 RWTS). Pinned: `dos32_boot_trace`.

### `.woz`

Started as a port of [D] MAME `lib/formats/woz_dsk.cpp`; the reference is
now the format's own specification, [B] WOZ 2.1 reference
(applesaucefdc.com), cited in `DiskImage.cpp` / `DiskImageWozFlux.cpp`. Where
the two differ the spec wins: header CRC checked (a damaged WOZ mounts
read-only), FLUX converted at the machine's own LSS cycle, weak bits at the
spec's ~30 % — all below. WOZ stores raw bit
cells — survives copy protections that tweak timing. WOZ1 (160 ×
6656-byte slots, `bit_count` @+6648 u16) and WOZ2 (160 × 8-byte TRK
headers, data at `starting_block × 512`, `bit_count` u32). Bits
MSB-first. All 160 TMAP quarter-track slots are unpacked (FLUX
takes precedence over TMAP for a populated slot), so sub-qt
protection positions (Locksmith, David-DOS) are preserved.

**Write-back**: `loadWoz()` snapshots file to `wozRaw` +
per-qt-track `(byteOff, byteLen, bitCount)`; `writeFlux()` splices
into `bitStream[qt]`; `takeWriteBack()` repacks, and `commitWriteBack()`
recomputes the header CRC32 over the payload that reaches the file (since
2026-11-05; it used to write 0, the "not computed" value — § A damaged WOZ
mounts read-only) and commits through `writeFileAtomic`
— sibling temp + `fsync` + rename, re-emitting the 2IMG/MacBinary envelope
around `wozRaw` when `twoImgFormat` (capture `DiskImage::takeWriteBack` in
`DiskImage.cpp`, commit in `DiskImage_WriteBack.cpp`). It has never
rewritten in place.
`isWriteProtected()` honours `INFO.write_protected`, the notch
(host read-only bit) and the process write-back default. `DiskIICard::insertDisk` forces
`useBitLss=true` when any drive holds WOZ. Pinned:
`woz_load_smoke`, `woz_writeback_smoke`.

**A write to a track the image does not carry** (TMAP `$FF`, how
Applesauce images a half-used disk) is unformatted surface, and it takes
the write: `allocateWozTrack` (`DiskImageWozFlux.cpp`) adds a TRKS slot to
`wozRaw` on the first write — WOZ2: a free 8-byte header and blocks
appended at TRKS's block-aligned end, later block numbers (other tracks,
the FLUX chunk at INFO+46) shifted, `largest_track` raised; WOZ1: one more
6656-byte slot — points that quarter-track's TMAP entry at it, and seeds a
blank bit stream as long as the nearest populated whole track. Only the
written quarter-track is mapped, not its neighbours. Save, autosave and
sessions need nothing more: they splice `bitStream` at `wozQtByteOff` as
for any track. A WOZ that cannot grow (TRKS not block-aligned, no free
header, 16 MiB) refuses the write with one warning per quarter-track.
Pinned: `woz_unmapped_track_write` (WOZ2, WOZ1, save + reload, a chunk
after TRKS, write protection) and `diskii_format_woz_unmapped` (DOS 3.3
INIT, CATALOG and SAVE/LOAD on a WOZ that carried track 0 only).

### FLUX tracks: the last byte is the transition that closes the loop *(2026-11-01)*

[B] WOZ 2.1 reference (TRKS) and MOOF reference, applesaucefdc.com: *"Each
byte represents a single flux transition and its value is the number of
ticks since the previous flux transition"*; 255 continues the delta; the
streams *"are properly looped so there is no time warp when wrapping"*. So
the **last** non-255 byte is a transition — at cumulative tick == period,
i.e. angular position 0 — and [D] MAME `as_dsk.cpp:81-102` @ `mame0287`
pushes a pulse there (*"There is always a pulse at index, and it's the last
one in the stream"*). Both POM2 loaders (`DiskImage.cpp`, `Disk35Image.cpp`)
treated it as a time marker and dropped it until 2026-11-01: one transition
lost per revolution, a 1 read as 0 at the seam, and on a 3.5" image the
sector under the seam undecodable (*"decoded 11 of 1600 blocks"* on the
mutant). The writers (`DiskImageWozFlux.cpp`, `Disk35Image_Bitstream.cpp`)
now start after the first transition and end on it one period later, so a
track as loaded rewrites byte for byte. Consequences: a track whose
transition at 0 was overwritten saves **rotated** onto its first remaining
transition (no Apple drive has an index sensor; not measured on a capture);
a track with no transition cannot exist in this format and reloads as a
single pulse at 0. Pinned by `moof35_load` (seam inside a data field),
`woz_writeback_smoke` (byte-for-byte rewrite, rotation) and `woz_bit_timing_smoke`.
`docs/audits/parite-flopimg-as_dsk-wozfdc-2026-11-01.md`.

### FLUX tracks: ticks fall on the machine's own LSS cycles *(2026-11-06)*

[B] A WOZ flux stream counts **125 ns ticks**. [B] The sequencer steps twice
per bus cycle (Sather), so an LSS cycle is **488.9 ns** on an NTSC machine
(1 022 727 Hz) and **492.3 ns** on a PAL one (1 015 625 Hz) — 176/45 and
256/65 ticks, not 4. POM2 divided by a flat 4, which played every flux track
**2.27 % fast** (1.56 % on PAL): a cell an Apple II wrote — 4 bus cycles,
31.3 ticks — came back as 7.82 LSS cycles where the same cell on a BIT track
is 8. [D] Casso converts the same way (`Disk2NibbleEngine.h:135-143` @
`2d899adf`); MAME instead stretches every flux track to exactly 200 ms
(`as_dsk.cpp:81-101` @ `mame0287`).

`DiskImage::fluxTicksToLss` / `lssToFluxTicks` (`DiskImage.h`) carry the
ratio as the bus clock, `setFluxClockHz`. The drive tells its medium:
`DiskIICard::syncFluxClock` on `setCpuClock` / `setStandardClock`, on every
insert and on a session restore — the **standard** bus clock, never an
accelerator's. The ticks (`wozQtFluxTicks`) are the surface; `fluxStream` /
`bitStream` of a flux quarter track are its projection, made **on first use**
(`projectFluxTrack`, from `expandTrackFlux` / `expandTrackBits`) so a clock
change or a mount projects one track under the lock, not 160. Rounding: a
transition belongs to the cycle it happens in (floor), a revolution lasts
until its last tick is over (ceil), a cycle starts at the first tick that
belongs to it (ceil) — so a position the LSS wrote reads back on the cycle it
was written at, and a write window covers exactly the ticks that project into
it. A 200 ms revolution is 409 091 cycles NTSC, 406 250 PAL.

**Bit tracks did not move.** A bit track records cells and a nominal width;
playing a nominal 4 µs cell in 8 LSS cycles (3.911 µs) is a convention, and
8 LSS cycles is the cell a Disk II writes. The note above `lssCyclesPerCell`
has the numbers.

Pinned by `woz_writeback_smoke` (`testFluxTimeBase`: both ratios, a write
that survives save + reload, an idempotent rewrite; the mechanics tests run on
a 1 MHz bus where a cycle is exactly 4 ticks) and `device_standard_clock`
(the card tells a mounted disk, and one inserted afterwards). **Not verified:
no real FLUX image is in the corpus** — the test-media archive holds one WOZ
(`fastloader.woz`, a WOZ1, so no FLUX chunk) and the tree none.

### WOZ2 `optimal_bit_timing`

INFO+39 (units of 125 ns) — bit-cell duration. Default 32 = 4 µs =
standard cell @ 2 MHz LSS = 8 LSS cyc/cell. `loadWoz` reads when
`info_version >= 2`, accepts [8, 64] (anything else keeps 32), stores in `optimalBitTiming`.
The cell grid is built in QUARTER LSS cycles, the field's own unit
(`cellQuarters()` = `optimalBitTiming`, 2026-11-18): cell `i` is centred at
`(i·q + q/2)/4`, starts at `ceil(i·q/4)` (`cellStartLss`, the exact inverse of
`cellAtLss` = `⌊4t/q⌋`), and a track lasts `(bits·q + 2)/4` cycles. For any
multiple of 4 that is the old integer grid (32: `8i + 4`, `8·bits`), byte for
byte; for 33 (Prisoner 2) it is 8.25 cycles a cell, which the earlier
`optimalBitTiming / 4` truncated to 8. `lssCyclesPerCell()` stays as the
nominal integer for the non-WOZ write framer. Pinned:
`woz_bit_timing_smoke` (obt 32/40/28/33 + WOZ1 fallback, a write splice at
33) and the protected corpus's `prisoner2`.

**A declared fast cell is checked against the platter** (`WozBitTiming.h`,
2026-11-23). A value under 32 is raised by one 125 ns step when the median
track fills one 300 RPM revolution at exactly that step: the field was
rounded down. 32 and slower, and any other mismatch, are never touched (a
synthetic track proves nothing about rotation). Mr. Do declares 29 for
53,367-bit tracks (193.8 ms a turn) and boots only at 30. At 29 the latch
holds a finished nibble for 6.5 CPU cycles, under the boot PROM's 7-cycle
poll, so the PROM loses nibbles on the silicon's own terms. The evidence and
the P6 simulation behind it are in
[docs/audits/protected-woz-three-way-2026-11-23.md](docs/audits/protected-woz-three-way-2026-11-23.md).
The loader logs the substitution. Pinned by `woz_bit_timing_smoke`
(`checkFastObtAgainstRevolution`) and the protected corpus's `mr-do`.

**The platter's speed drifts** (`DiskImageWozFlux.cpp`, 2026-11-24). A WOZ
track's flux events (bit-cell and FLUX alike, not weak-zone pulses) are
served with a smooth offset of at most ±8 LSS cycles. It is interpolated
between knots every 4096 cycles, drawn per (revolution, knot) from a hash,
and 0 at both ends of a turn. `getNextTransition` searches 9 cycles early
and skips events that drifted into the past, so no event is lost or served
twice; `nextTransitionRaw` is the steady lookup.

Without it, a CPU loop phase-locks to the disk. Glutton failed for that
reason ([audit](docs/audits/protected-woz-three-way-2026-11-23.md)).
`.dsk`/`.nib` keep the steady platter. `setSpeedDrift(false)` restores it
for a WOZ in tests that pin exact sequencer cycles. Pinned by
`woz_bit_timing_smoke` (`checkSpeedDrift`) and the protected corpus's
`glutton`.

### Disks from a URL or an archive (`MediaSource`)

`resolveMediaSource(source, cacheDir)` runs before any mount and outside
`stateMutex`: an http(s) URL is fetched with the host's curl (http allowed,
a 34 MB cap, `--proto-redir =http,https`), a `.gz` is inflated
(`ZipMember.h` `gunzip`: FEXTRA/FNAME/FCOMMENT/FHCRC skipped, ISIZE capped,
CRC-32 checked), a `.zip` gives its first member whose extension a drive
takes (`__MACOSX/._*` skipped), and so does a `.7z` (`SevenZipArchive.h`,
below). An archive's own `.m3u` (the first in the archive's order) decides
which disk that is and the order of the set, read as the libretro core reads
one (`archive_content.cpp`): lines relative to its folder, matched as spelt
then case-blind, `#` lines and `|label` dropped, disks it does not hold
skipped, and a playlist that names none of the archive's disks ignored. The
order is kept as `<key>.m3u` in the cache (one leaf a line; no `-` after the
key, so no member's copy can take that name), and `mediaSetOf` returns the
playlist's disks in that order — or, with none, every `<key>-` disk by name. The result is a file in
`<user data>/media_cache` named `<key>-<name>`; the key is the URL, or the
archive's CANONICAL path (`weakly_canonical`: a symlinked folder or another
case is the same file) + size + date — a changed archive is unpacked afresh,
an unchanged one reuses the copy and keeps what the guest wrote. Only a URL
loses a `?query` / `#fragment` from its name; in a local path, a member or a
gzip FNAME `#` and `?` are part of the name. A download whose body is an
HTML / XML page (a soft 404) is refused and never cached — a stale one is
dropped on the next resolve — and a zip or gzip served under a name without
the extension gets it, so it is unpacked (`mediaBodyIsWebPage`,
`mediaArchiveExtension`). Callers: the
CLI positional (before the window), `insertAndBootImage` (drops, Insert
disk and boot), `mountEmptyDrive` (a drive's picker, a drop on a drive),
and File ▸ Open disk from URL, whose download runs on a guarded thread and
can be cancelled; `pom2_headless --disk` too. A dropped zip with no disk
falls through to the ROM import; if nothing installs, the refusal is the
archive's own error (`explainMediaSourceRefusal`), not "no disk format". Pinned by `media_source` (archives built in the test, an
unreachable URL); checked by hand against Asimov.

### .7z archives (`SevenZipArchive`)

One reader for the desktop (`MediaSource`, above) and the libretro core
(`archive_content.cpp`), over Igor Pavlov's LZMA SDK — 7-Zip 24.09's `C/`
decoder, public domain, byte-identical in `src/third_party/lzma/`
(`POM2_VENDOR.md`: source archive and its SHA-256). It decodes LZMA, LZMA2,
PPMd, the BCJ/BCJ2/ARM/ARM64/PPC/SPARC/IA64/RISC-V filters, Delta and
"copy": what 7-Zip, p7zip and libarchive write by default. Deflate, BZip2
and AES are not in the C SDK — such a member is refused as UNSUPPORTED, in
those words, and the player unpacks it on the host.

- **Built as the OBJECT library `pom2_lzma`** (`cmake/Pom2Lzma.cmake`), C,
  hidden visibility, PIC, linked by every target that compiles
  `SevenZipArchive.cpp`: as an object library its objects land in the target
  itself, so the static web core (`LIBRETRO_STATIC`, merged by an MRI
  script) carries them with no second archive.
- **Every SDK name is renamed `pom2_lzma_<name>`** (`Pom2LzmaPrefix.h`,
  forced first into each SDK file and included first by
  `SevenZipArchive.cpp`). RetroArch links its own, older copy of this SDK
  (`deps/7zip`): a static core with the plain names collides with it at
  link time. A newer SDK may add names — `nm -g --defined-only` over the
  objects must show only `pom2_lzma_` ones.
- **A 7z decodes a solid block whole.** Every block's declared unpacked size
  is checked against the caller's ceiling at `open`, before anything is
  decoded (256 MiB on both sides), and the SDK allocates through a capped
  `ISzAlloc`: a PPMd header names its own model size — 16 MiB from
  libarchive for five bytes, 192 MB at 7-Zip's `-mx9`, up to 4 GiB from a
  hostile one — so the cap is `max(block + 1 MiB, 256 MiB)`.
- **The SDK's block cache is flushed on every failure.** `SzArEx_Extract`
  marks the block cached before decoding it; kept after an UNSUPPORTED, the
  next member of that block was read out of a half-written buffer and
  reported as a CRC failure — "damaged", sending the player to download a
  good archive again (`seven_zip_archive` § 2).
- **Unaligned reads are the SDK's design** on x86 and arm64
  (`MY_CPU_LE_UNALIGN`): a `POM2_SANITIZE=…undefined…` build compiles
  `pom2_lzma` with `-fno-sanitize=alignment`, every other check kept.

- **The browser build** runs the same `MediaSource`: its file selector
  (`wasm/browser_files.js`) and its links (`?url=`, `?sNdM=`,
  `wasm/setup_link.js`) pass a `.zip` / `.7z` / `.gz` through as it is, and
  the boot positional or `--mount` unpacks it. The cache is under
  `/home/web_user` (MEMFS): it lives as long as the tab, like an upload.
  `mediaSourceOf(local)` names the archive the RETURNED image came out of,
  so File ▸ Copy link puts the archive's URL in the link — only for that
  image: another side of the set is not what the link would boot.

Pinned by `seven_zip_archive` (LZMA, LZMA2, PPMd and BZip2 archives written
by bsdtar, every byte of one flipped in turn, every truncation),
`media_source` § 6 and `pom2_libretro_formats` (7z archives written by
Python's liblzma from `7zFormat.txt`, booted through the core), and in the
browser by `browser_files`, `wasm_setup_link` and `wasm_links_smoke` (a
"copy"-method 7z served over HTTP, booted in Chrome, its link copied back).

### DiskIICard

> **Further reading — a debugging method worth reusing.** sbabcoc's
> ReplicApple2Plus keeps a 32-step log of a DOS 3.3 boot failure
> (`DOS33-BOOT-INVESTIGATION.md`): every hypothesis tested against real
> hardware (Virtual ][ breakpoints on a real boot), the dead ends recorded
> as "do not re-investigate", and two root causes in the stepper — the
> head moved half the distance per phase change, and a remembered "current
> phase" drifted away from the head (a magnet opposite the head moves
> nothing). POM2's stepper is MAME's and has neither; the log is the model
> to follow for the next disk hunt that resists.

256-byte P5A boot PROM, Apple 341-0027-A (CRC `ce7144f6`), loaded by
`loadBootRom("roms/disk2.rom")`; the P6 sequencer by
`loadLssRom("roms/diskii_p6.rom")`. Neither is embedded any more
(2026-10-29, both are Apple's). Without `disk2.rom` the card boots with
**POM2's own PROM** (`DiskIIBootRom.h`, `usingPom2BootRom()`), assembled per
slot with `SlotRomAsm` from the boot protocol rather than Apple's bytes: the
`$Cn01/03/05/07` signature, `$CnFF=$00`, the `$Cn5C` read entry (sector
`$3D` into `($26)`, then INC `$27`/`$3D` while `$3D < ($0800)`, then
`JMP $0801` with A = `$3D`, X = slot×16), `$2B` = slot×16. Being per-slot it
reads `$C0nC` absolute, which frees X to decode 6-and-2 during the read (21
of the 32 cycles a nibble takes). It boots DOS 3.3 and ProDOS. ProDOS's
block 0 is the hard client: it COPIES `$Cn63-$CnEA` into `$09F7` as its own
sector reader, enters at `$63` with a nibble in A, the mode pushed and
X = slot×16, rewrites the branch operands at `$66 $7C $82 $9D $A3 $A5`, writes
`$AC` at `$D4` and appends its return at `$EB`; it also reads back `$40` (the
track last seen) to re-seek. So `$5C-$EA` sits on that grid, which
`buildDiskIIBootRom()` verifies after assembling. The grid makes `$5C-$A5`
resemble Apple's routine in shape (every operand ProDOS rewrites, and the
zero page it reads, are fixed); the decode inside the grid is POM2's own.
Without the P6, .dsk/.po/.nib run the legacy
gate and a WOZ goes through **POM2's own sequencer**
(`DiskIICard::ownSequencerStep`), called per LSS cycle in place of the table
lookup while `lssTable_` is false. It is a data separator, not a re-encoded
table: a pulse marks its cell as a 1 and re-times the cell clock (decision 4
LSS cycles later, a 0 every 8 after), bits shift in until bit 7, and the
finished byte is held — zeros ignored, the first 1 folded in at the next
decision — for 8 CPU cycles (16 after a sync byte), the windows
`lss_window_probe` measured on Apple's P6. It writes too, on the same cell
clock (so writing picks up reading's phase): the register takes the bus every
cycle while Q6 is high, shifts once per cell while Q6 is low, and the bit 7
it held at the decision point goes out 5 LSS cycles later as a write-line
flip. With RWTS's load-then-shift spacing (STA $C0nD,X / ORA $C0nC,X, 4 CPU
cycles) that lays down Apple's flux exactly at every phase; a shift started
5-7 cycles after the load can differ by one sync bit (`lss_write_probe`
measures 96/128 over those). Where in the cell the flip falls is not
observable — a WOZ track keeps transitions per bit cell. Its counters are in
the snapshot (`D2S1` v5, two bytes after the v4 write burst; older blobs
start it fresh), because `session_snapshot` restores a WOZ mid-read and
demands the same nibbles after. Pinned: `diskii_own_sequencer` (same stream
hash, hold windows and 12 M-cycle boot as Apple's P6, and the same flux from
32 RWTS-shaped write bursts). Pinned:
`diskii_pom2_boot_prom` (Apple's PROM as the control).
Apple's PROM autodetects its slot via `JSR $FF58 / TSX / LDA $0100,X`;
POM2's is generated for its slot. Soft
switches `$C0E0-$C0EF`: phases, motor, drive_select, Q6L/Q6H,
Q7L/Q7H.

**Boot signature** ([B] ProDOS 8 Technical Note #20, "Mirrored Devices and SmartPort": the block-device signature ProDOS checks at boot — not the 1979 Apple II Reference Manual, which predates ProDOS): `$Cn00` starts with
`$20 ?? $00 $03` at offsets 1/3/5 (JSR dispatch trio). `$Cn07`
identifies Disk II (`$3C`), SmartPort (`$00`), or a plain ProDOS block
interface (anything else — the synthetic SmartPort stub reads `$01`, the
HDV card `$3C` like AppleWin's). II+/unenhanced IIe
autostart requires `$Cn07=$3C`; Enhanced IIe checks only the first
three signature bytes. The scan runs from slot
7 down to slot 1, independently of the Drive Rack's display order.

`bootFromSlot()` validates the JSR trio so clicking "Boot" on a
non-bootable card warns + falls back to `coldBoot`. `$Cn07=$3C` is
NOT validated — would reject a SmartPort card.

**Drive switching** via `selectDrive(int)` mirrors MAME
`machine/wozfdc.cpp:264-291`. When motor active: flush in-flight
write on old drive (= MAME `mon_w(true)`), clear OLD drive's
`revolutionStartLssCycle` to `kNeverRev`, anchor NEW drive's to
current `lssCycle` (= MAME `mon_w(false)`). Per-drive
`revolutionStartLssCycle[2]` matches MAME
`floppy_image_device::m_revolution_start_time`. Disk angular
position = `(lssCycle - revolutionStartLssCycle[drive]) mod
track_period`. Pinned: `disk_drive2_smoke`,
`mame_lss_parity_smoke`.

### DiskII multi-instances

**Ten** card keys may sit in more than one slot —
`SlotConfigurationCoordinator::isMultiInstance`
returns true for the storage cards `diskii`, `cffa`, `cffa3`, `smartport35`,
`superdrive` and `liron`
and, since 2026-09-12 (bug hunt #19, TRIBU's two Mockingboards), the sound
cards `mockingboard`, `mockingboard_c`, `phasor` and `echoplus`; every other
key is red-flagged as a duplicate. (`firstOccurrence` is gone. The Slot Config panel's own
`isDuplicate` lambda used to short-circuit on `"diskii"` alone, so it warned
about a second `cffa` / `smartport35` / `liron` that the coordinator would
accept; since 2026-09-12 it calls `isMultiInstance` too, so the UI-only
divergence is closed.)
Two Disk II cards load the same `disk2.rom` + `diskii_p6.rom`. Per-card
2 drives + LSS state.

**Primary**: there is no cached card list. `MainWindow::diskIICards()` queries
the SlotBus live, in slot-ascending order, and `MainWindow::primaryDiskII()`
is the lowest-slot one. Per-slot persistence:
`disk_path_slotN[_drive2]` / `disk_writeback_slotN`, the key spelled in exactly one
place (`pom2::diskIIPathSettingKey`, `StorageCoordinator.h`). Primary also
writes legacy unsuffixed keys for older builds. A profile switch captures
`StorageCoordinator::captureRebuildSnapshot(bus)` → `RebuildSnapshot`
from live cards before tear-down. **IWM wiring**: only slot-6
`DiskIICard` calls `card->setIWM(&controller->iwm())`.

### Two read paths

- **Bit-level LSS** (explicitly loaded P6 dump, any mounted WOZ, or a
  13-sector disk served with its boot PROM) — a port of MAME
  `machine/wozfdc.cpp` + flux-event subset of `imagedev/floppy.cpp`, not
  verbatim: the write head follows ENABLE, every flush site re-bases the
  burst, the revolution anchor moves (§§ below), and with no P6 dump
  `ownSequencerStep` replaces the table lookup (§ DiskIICard). MAME `cycles` = 2× CPU clock.
  `lssSync(extra)` catches up from `lssCycle` to `cyclesLimit =
  cpuCycleTotal*2 + extra`. PULSE from
  `DiskImage::getNextTransition(track, lssCycle)` (event @
  `cellIdx*8 + 4`, cell centre). Reads of `$C0EC` pass `extra=1`
  after `control()` (read-pipe latency). P6 PROM (341-0028-A)
  indexed by `(state<<4) | (Q7<<3) | (Q6<<2) | (QA<<1) | (!PULSE)`.
  Pinned: `diskii_lss_smoke`, `mame_lss_parity_smoke`.
- **Legacy 32-cycle gate** (no explicitly loaded P6 dump and no mounted WOZ) — `kCyclesPerNibble = 32`;
  nibble every 32 cycles, `byteReady` toggles for BPL spins.
  2–3× faster than LSS in stock boots.

**An empty drive delivers noise, not silence.** Both gates have to answer a
guest that polls `LDA $C08C,X / BPL -3` on a drive with nothing in it — every
multi-disk game does this on drive 2. The legacy gate returns `$FF`
(`deviceSelectRead`); the LSS branch in `lssSync`'s `!isLoaded()` case
synthesises one pseudo-random byte per 8 bit cells (64 LSS cycles) with bit 7
set, hashed from the cycle cursor so snapshot restore and rewind replay it
identically. Freezing the data register instead hangs the machine: bit 7
never comes up, so the guest never reaches the timeout that would have
turned this into an I/O error (Ultima V's *Save Music Configuration*;
history: CHANGELOG 2026-08-21). Pinned: `diskii_empty_drive`.

### Bit-stream expansion

`DiskImage::bitAt(track, idx)` lazily walks nibble buffer, emits 8
cells per non-FF byte + 2 trailing zero cells per `$FF` inside a
run ≥ `kSyncMinRun = 5` consecutive `$FF`. Sync-FF padding lets
the LSS lose alignment in sync gaps and resync on the next prologue.
`.nib` path skips padding (every byte = 8 cells, total 53248). Cache
invalidates on `writeNibbleAt`.

The ≥5 threshold avoids matching the naturally-occurring 2-byte
in-field `$FF` pairs (4-and-4 address checksum when `vol ^ track ^
sector == $FF`, or 6-and-2 data XOR producing disk `$FF` from
source `$FF $00 $FF`).

### Flux-event view

`fluxEvents(track)` + `trackPeriod(track)` — one event per "1" cell
at LSS-cycle `cellIdx*8 + 4`. `getNextTransition` follows [D] MAME
`floppy_image_device::get_next_transition` and wraps across revs; unlike
MAME, the revolution anchor moves (per-track padded period, re-based on
every head step — the next two paragraphs).
`writeFlux(track, start, end, count, transitions)` splices flux
window back into nibble buffer.

**The revolution anchor is rolled forward before every reduction**
*(2026-09-08, bug hunt #7)*. `find_position` is `(t − anchor) mod period`;
MAME's period is a constant `m_rev_time`, POM2's non-WOZ period is the
track's PADDED cell count (`expandTrackBits` adds 2 cells per sync `$FF`),
so every write that lays a sync run down changes it, and an anchor set once
at motor-on drifts by revolutions × ΔP — enough to break a DOS 3.3 INIT.
`lssSync` advances `revolutionStartLssCycle` by whole periods so
`t − anchor` stays inside one revolution; the flushes and `control()` case
`$E` read the corrected value. Companion rule in `writeFlux`: a burst
re-armed within 8 nibble-times of the last one (`resumes`) is the same pass
of the head — DOS drops Q7 for ~50 CPU cycles between address and data
fields — and carries the nibble cursor forward instead of re-deriving the
angle from a cell-width map the previous burst just rewrote. Pinned by
`diskii_format_smoke` and `disk_writeflux_framing`.

**…and re-based on every head step** *(2026-11-05)*. Same root — a period
that is per track where MAME's is one constant — on the other axis. A disk
turns as one piece, so a head that moves keeps its FRACTION of the turn; the
anchor arithmetic kept the offset in cycles instead, and between two WOZ
tracks of 50,000 and 52,000 cells that is 3.5 % of a revolution, some 220
nibbles. `DiskIICard::carryAngleAcrossStep` (`DiskIICard_Cycles.cpp`) scales
the position by `new period / old period` at each quarter-track step, the
formula the WOZ 2.1 reference gives under "Cross-Track Synchronization"
(grade B), with its stand-in of 51,200 cells for an empty quarter-track so the
angle survives a TMAP `$FF` on the way. Rounded to nearest: a seek is up to
160 steps and a floor would walk the platter back half a cycle each. With the
spindle stopped the remembered position is scaled instead. No new state, so
snapshots are unchanged. Tracks of one length are left alone — a sector
image as loaded; after guest writes its padded periods drift by a few cells
and the carry applies there too, by ratios within 0.1 % of 1. That moved a
DOS SAVE's rotational waits by a revolution and exposed a test that flushed
without waiting for it (`diskii_unformatted_disk`: its waits matched the
echoed command line; the old save swallowed the half-written sector, the
whole-track rule refused it).
One documented limit: in the first revolution after power-on the anchor would
have to go negative (`-1` is "never spun") and the step leaves it alone.
Pinned by `diskii_track_reach_weak` case 3. Not done for the 3.5" drive.

**The write head follows the ENABLE line, not the motor latch** — on the
Disk II card and on the IWM it stands in for on a //c. IWM spec rev 19 p. 7
("The combination of L7 and Motor-On and /underrun enables /WRREQ low") and
p. 8 ("Motor-On is synonomous with either /ENBL1 or /ENBL2 being low", held
about a second after the latch drops). MAME's `iwm.cpp` gates its write state
on the latch bit; POM2's `control()` case `$F` does not, and must not be
"aligned". The //c firmware never arms a write in that window:
`iic_diskii_after_smartport` counts the write bursts across a read-only copy
with SmartPort calls inside every coast — zero.

**An UNFORMATTED diskette** *(2026-09-16)*. A zero-filled `.dsk` is not
one, and calling it one is the mistake this paragraph exists to stop.
Every loader NIBBLIZES on insert, so 143 360 bytes of zeros mount as a
perfectly formatted disk whose 560 sectors happen to hold zeros — RWTS
finds every address field and `CATALOG` works. A diskette out of its
wrapper has no address fields at ALL, and that is the medium a format has
to CREATE rather than overwrite.

`DiskImage::eraseSurface()` is that medium: every nibble `$00`, so every
cell is a 0 and the track carries zero flux events. Reads then take the
two paths MAME takes over unmagnetised surface — `kFluxNever` +
`DiskIICard::advanceNoise` while a track is wholly blank, and the
weak-zone pulse train (`kWeakGapLss`, the WOZ reference's 4-cell window)
over whatever is still blank once a format has started on it. The noise
shortcut applies in READ mode only (Q6 low): with Q6 high the guest is
sensing write-protect, and noise — bit 7 always set — made a writable blank
disk read as protected on every machine with slots. RWTS
answers I/O ERROR to every read, and a real DOS 3.3 `INIT` writes the
address and data fields through `writeFlux` onto virgin surface exactly
as it does on iron; the result CATALOGs, SAVEs and writes back to the
file as an ordinary image. `DiskIICard::insertBlankDisk(drive, path)`
mounts one and refuses rather than silently handing back a formatted disk
if the medium declines the erase.

**Three ways in.** `DiskImage::createBlankFile(path)` makes the backing
file and **refuses to overwrite an existing one** — "new blank disk"
landing on somebody's only copy of a game has no undo — and
`pom2::mountBlankDiskII` is the off-lock two-phase mount, which applies
the erase between `prepareDisk` and `installDisk` (it belongs with the
decode, not inside `stateMutex`). Above both sits
`MainWindow::insertBlankDiskette(drive, path, …)`, which generates a
non-colliding name under `disks_5.4/` when `path` is empty and deletes
the file again if the mount fails. The Disk Library's **New Blank**
button (drive 2 by default — drive 1 holds what you booted, and the disk
you format is the other one, which is what `INIT HELLO,D2` says) and the
CLI's `--blank-disk [1|2:]<path>` both go through it. The CLI form runs
in the same deferred step as the positional boot disk and AFTER it, so
`POM2 dos33.dsk --blank-disk new.dsk` comes up booted with a virgin
diskette waiting in drive 2. Parsing pinned by `cli_kiosk`, including
that a Windows path (`C:\disks\new.dsk`) is not eaten as a drive prefix
and that a bare `2:` is refused instead of becoming a file called `2:`.

The UNFORMATTED state is **not persistable** in a `.dsk`/`.do`/`.po`: the
container has no way to say "no address field here", so it lives from the
mount until the guest formats. WOZ says it properly with a TMAP entry of
`$FF`, and `eraseSurface` leaves a WOZ alone for the reason
`writeNibbleAt` documents — its surface is `bitStream`/`wozRaw`, not the
nibble buffer. Pinned by `diskii_unformatted_disk`, whose companion
`diskii_format_smoke` only ever proved POM2 could RE-format.

**Both read gates must make that noise** *(2026-09-16)*. The **legacy
32-cycle nibble gate** (taken when no `diskii_p6.rom` is loaded and no WOZ is
mounted — since packages carry no ROM, that includes a fresh install and the
browser) would hand an erased `$00` slot straight to the CPU,
and `LDA $C08C,X / BPL -3` would wait for ever instead of reaching I/O
ERROR. `legacyAdvance` serves `legacyNoiseNibble()` — the same
hash-of-the-cycle-cursor shape as `advanceNoise`, for the same
rewind-determinism reason — wherever the slot is `$00`.

One container genuinely cannot do it: a blank **`.nib`**. A raw nibble
stream has no sync semantics (`expandTrackBits` gives every byte a flat 8
cells, by design — see `trackBitLength`), so the `$FF` runs a format lays
down are not self-sync on read-back, and the LSS cannot re-frame after
the weak noise in the gaps Q7 leaves between an address field and its
data field: DOS 3.3 `INIT` on an all-`$00` `.nib` fails its verify on track
0, while prefilling it with `$AA` or `$FF` completes — which isolates it to
the missing sync padding rather than to the blank surface.

**A SAVE must survive the host** *(2026-09-16, bug hunt)*. Three resets
that MAME never does were removed: `commitInFlightWrite` no longer drops
`writeLineActive` (the burst continues after a commit, and the lost level
inverted a bit of the sector in flight); `installPreparedLocked` and
`takeEjectWriteBack` touch only the changed DRIVE — never the sequencer
address, the data register, the write latch or the burst — so a mount or an
eject on drive 2 no longer corrupts a write on drive 1; and the legacy gate
answers `$C0nE` with Q6 high as the second half of the write-protect sense
(DOS branches on that read), instead of 0. Pinned by `diskii_write_integrity`
on both read gates, and by `diskii_motor_coast` for the motor countdown both
gates share, which a read-gate switch used to zero or mis-promote.

**A surface with no flux must still make noise** *(2026-09-07)*. A track
with no events at all — a WOZ whose TMAP marks the quarter-track `$FF`, a
35-track image seeked past 34, the gap between half-tracks a nibble scanner
walks — returned `kFluxNever`, so PULSE never fired, no byte was ever ready,
and `LDA $C08C,X / BPL` span for ever. That is the empty-drive hang one step
further in: MAME's read amplifier picks up noise off unwritten oxide, and so
does POM2 now. The substitution is in the **controller**, not the image:
`DiskIICard::lssSync` calls `advanceNoise()` when the next transition is
`kFluxNever` — **read mode only**, because a
write must not be fed invented transitions.

**Weak bits are a 30 % draw, placed as the WOZ reference says** *(density
2026-11-06, it was 50 %; placement 2026-11-24, it was MAME's)*. [B] WOZ 2.1
reference, "Freaking Out Like a MC3470": while the head's 4-cell window is
all zeros, the read channel outputs a random bit, *"roughly 30%"* of them 1
(`kWeakOnes`). So a run of 4 zeros (20 µs between transitions,
`kWeakGapLss = 36` LSS cycles to tolerate drift) is already weak, and the
fake bits fall on the cell grid from the 3rd zero (12 µs, `kWeakFirstLss`)
to the cell before the next transition, one candidate a cell re-drawn per
revolution, and off the platter's drift. Three placements were measured on
the woz-a-day corpus (2026-11-24), each title under several hash salts (a
test-only build): drifted with the surface, Fighter Command's loader hung;
jittered ±1.5 µs around the cell, Vortex failed under 2 salts of 6 (a fake
bit too near a real one broke an ordinary sector); on the grid and
undrifted, the 107 most weak-bit-heavy titles and Vortex booted under every
salt — which is
exactly what a weak-bit copy protection measures. [D] MAME @ `mame0287`
waits 16 µs (`m_amplifier_freakout_time`) and puts its candidates in the
middle of 4 µs intervals from there (18 µs, 22 µs…), at 50 %
(`floppy.cpp:1132-1152`); POM2 followed that walk until 2026-11-24, and a
4-zero run then had one candidate half a cell before the real pulse, so it
always framed the same way. *Decimal and Percent Word Problems* looks for
`BF DA EF AF` behind such runs and finds it only on a turn that frames them
differently: it booted in AppleWin (which follows the reference, @ 6e6df2cb
`Disk.cpp` `DataLatchReadWriteWOZ`), not in MAME or POM2. [B] The MC3470
data sheet shows a fixed-gain amplifier — no AGC — so the usual "the
amplifier hunts" story is not supported by the chip. [A] No measurement
found, and no known protection counts the ones.
The blank-TRACK path (`advanceNoise`) is still a byte-level stand-in, about
56 % ones.
The revolution term is `base / period`, not `fullRevs`, because
`DiskIICard::lssSync` re-bases the anchor every revolution and pins
`fullRevs` at 0. Still deterministic in (revolution, zone, interval), so a
rewind re-reads the same surface. An ordinary GCR surface never reaches the
threshold — 24 LSS cycles at the standard 4 µs cell — so normal tracks stay
byte-repeatable, which `diskii_lss_smoke` pins alongside the weak-zone
angles; `diskii_track_reach_weak` pins the train. The same pin covers **the
head's reach**: the stepper clamps to the *drive's* range as MAME does (42
tracks for the 5.25" SD drive; POM2 caps at `kQuarterTrackMax =
kQuarterTracks - 1`, quarter-track 159 = track 39.75, since bug hunt
2026-11-07), not to the
image's, so every TMAP slot `loadWoz` fills is reachable; past a 35-track
`.dsk`'s data the expander yields an empty stream and the position reads as
amplifier noise, which is what the surface holds. Noted, not changed: `.nib`
bytes get flat 8-cell timing (no self-sync slip); a 3.5" WOZ/MOOF CRC mismatch is
still refused (`Disk35Image`); the 5.25" loader mounts it read-only since
2026-11-05 (§ A damaged WOZ mounts read-only). Off-track positions on non-WOZ images serve
the whole track under the head, `DiskImage::wholeTrackOf`: 4k..4k+2 are
track k and 4k+3 is track k+1, AppleWin's `PhaseToTrack` (`ceil(phase) >>
1` on half-track phases; MAME leaves them empty instead). Until 2026-10-24
every off-track position rounded down, which AppleWin does not do, and a
write at 4k+3 put fields naming k+1 into track k's buffer. History: CHANGELOG 2026-09-09
(bug hunt #16).

**Write framing (non-WOZ).** A nibble store has no angular length, so
the flux the head lays down is FRAMED back into nibbles exactly as the
read sequencer frames it: skip 0-cells until a 1, then that 1 plus the
next seven cells are one nibble — the two 0-cells trailing a sync `$FF`
are skipped, which is what makes them sync. Nibbles are laid down
sequentially from the slot the head is over; a mid-nibble splice leaves
that nibble's old value (a real write splice leaves that stub) and
frames into the following slot. `DiskImage::writeFraming[track]` carries
the shift accumulator + destination slot across flushes, because
`DiskIICard` flushes every ~30 transitions and a nibble straddles chunks
constantly. **The cell grid comes from the write clock**
(`fr.origin = burst start`), not the revolution anchor: the head emits
one cell every `lssCyclesPerCell()` LSS cycles, so a burst's transitions
are exact multiples of that apart, whereas the revolution phase puts the
grid at an arbitrary sub-cell offset and rounds adjacent transitions into
the same cell. The anchor is consulted once, to pick the nibble the head
is over. Aligning the write to the OLD track's padded nibble grid (the
pre-2026-07 approach) mangled 345 of a data field's 353 nibbles the
moment the new content padded its sync run differently — see
[CHANGELOG 2026-07-28](CHANGELOG.md). Pinned:
`disk_writeflux_framing`; `POM2_TRACE_WRITEFLUX=1` dumps each splice
window. Note `disk_write_controller_smoke` exercises the **legacy**
32-cycle gate (it never calls `loadLssRom`), so it cannot cover this
path — the LSS/flux path runs whenever `roms/diskii_p6.rom` is loaded or a
WOZ is mounted. Packages carry no ROM since 2026-10-29, so a `.dsk` on a
fresh install (and always in the browser) runs the legacy gate.

**Every flush site re-bases the burst, and a stepper pulse is a flush
site** *(2026-09-09, bug hunt #12)*. A burst is spliced as
`[writeStartTime, lssCycle)` onto `headQuarterTrack[activeDrive]` **at
flush time**, so `commitInFlightWrite()` — the flush behind
`flushPendingWrites`, which `StorageCoordinator::flushAll` and an
insert/eject on the *other* drive run mid-burst — re-bases
`writeStartTime` along with `writePosition`, and `control()`'s phase branch
commits before the head moves (before `phaseOn` changes, so
`writingInhibited()` still sees the pre-step magnets); otherwise a write to
track 0 lands on track 1. MAME has the same shape (`write_flux` targets the
floppy's current cylinder and `seek_phase_w` never flushes); this is a
deliberate improvement consistent with `commitInFlightWrite`'s own
contract. Pinned by `diskii_write_burst` (real LSS through
`diskii_p6.rom`). `DiskImage::writeNibbleAt` refuses a WOZ: its surface is
the bit stream, and `expandTrackBits` will not rebuild `bitStream[qt]` for a
WOZ (`woz_nibble_write`).

**Write-back plumbing** (an opt-in until 2026-09-08, an opt-out since —
an absent key now restores a WRITABLE drive, pinned in
`storage_coordinator`). `disk_writeback[_slotN]` is
re-applied by `StorageCoordinator::restoreMediaFromSettings` once the whole
topology exists (`plugDiskII` builds empty hardware) *and* carried through
`pom2::switchProfile`'s `RebuildSnapshot` (`captureRebuildSnapshot` →
`restoreRebuildSnapshot`), because a profile switch rebuilds every card. Miss
either and the guest sees a write-protected disk (`isWriteProtected() ==
fileWriteProtected || hostReadOnly_ || !writeBackEnabled`) — DOS 3.3 answers
WRITE PROTECTED. A legacy `false` is migrated to the notch (§ The notch).

### ProDOSHardDiskCard (HDV — synthetic-block model)

Slot-plugged ProDOS hard disk (default slot 5, label `hdv`) backed by
`.hdv`/`.2mg`. **Deliberate divergence from MAME**: no ATA/SCSI, no
real ROM. The card fabricates its 256-byte slot ROM at runtime
(`buildRom`, hand-assembled 6502) and talks to a host-implemented
streaming protocol on `$C080+slot×16`:

```
off 0  write   block LO byte               (resets stream offset)
off 1  write   block HI byte               (resets stream offset)
off 2  read    next byte of selected 512 B block (auto-incr, wraps)
off 2  write   next byte INTO block         (write-back-gated)
off 3  read    status: bit7 = no image, bit6 = WP  (of the latched drive)
off 6  write   drive select: bit 7 = drive 2 (ProDOS's $43, verbatim)
```

**Two drives** *(2026-09-11)*. The card had one image; it has drive 1 and
drive 2 now, the AppleWin HDD card's shape — and the ceiling of a plain
(non-SmartPort, `$Cn07≠$00`) block device, because ProDOS names a unit by slot and one
drive bit, and ProDOS 8 2.4 remaps units 3+ onto other slots only for a
SmartPort card (`SmartPortCard`, up to eight HDV units, is where eight
hard disks live). `$CnFF` now points at an 8-byte entry at `$CnF2` —
`LDA $43 / STA $C0n6 / JMP dispatch`, in the free bytes above the
boot-failure message, because the dispatch region is exactly full — and the boot path goes
through it too. `$CnFE` is `$17`: bits 5-4 = one extra volume, which is
what makes ProDOS install `S<n>,D2` (measured: at `$07` it lists D1 only).
Drive 2 is therefore in DEVLST from boot, empty until mounted, and a disk
mounted there later needs no reboot. Every hardware path reads the latched
drive (`cur()`); the snapshot blob is `HDV2` (+ the drive byte; `HDV1`
loads as drive 1). Host side: the single-image `ProDOSBlockCard` API still
means **drive 1** — `hdv_path`, the HDV panel, the host folder, the CLI
auto-plug and the AI server all keep their meaning — except `saveDirty`,
`isBusy` and `tickActivityDecay`, which are card-wide; drive 2 is bay 1 of
the bay interface (Internal Disks & Media, the status bar, eject-all,
`blockBackings()` for the background autosave) and persists as
`hdv_path_drive2` / `hdv_writeback_drive2`, through the rebuild snapshot
too (`primaryHdvDrive2`). The Disk Library's mount-only adds into drive 2
when drive 1 is taken. Pinned by `hdv_two_drives` (the ROM driver on both
drives, and ProDOS listing S5,D1 + S5,D2) and `storage_coordinator`.

The ROM's READ arm returns `A = 0` on success: ProDOS 8 TRM § 6.3 wants
carry clear *and* the accumulator zero (WRITE and STATUS load `#$00` too).
`hdv_driver_result` pins the full (carry, A) contract of every arm.
History: CHANGELOG 2026-09-09 (bug hunt #14).

`deviceSelectRead/Write` move bytes via host `memcpy` — no GCR, no
flux. `$Cn07=$3C` *(2026-10-16; was `$01`)* — AppleWin's HDD firmware
signs the same way (`firmware/HDD/hddrvr.a65`, `start`: `LDA #$20 /
LDA #$00 / LDA #$03 / LDA #$3C`) so the four-byte autostart of the II+ and
the Unenhanced //e boots it; ProDOS 8 only treats `$00` as SmartPort, so
the card stays a plain block device driven through `$CnFF`. JSR trio
`$Cn01/03/05 = $20/$00/$03`. Pinned by `hdv_boot_scan`.

#### Register-level contract

*(2026-11-01)* The protocol table above says what the registers are **for**.
This says what the card **does**, including the cases where it does nothing
— which is what another implementation has to match for POM2's own
hand-assembled ROM (`buildRom`) to run against it unchanged.

It is written out because this card is POM2's **invention**: there is no MAME
file and no datasheet to cite, so the specification *is* the reference, and a
behaviour nobody wrote down is a behaviour nobody can reproduce. The model is
§ 5.3 of the Host File Transfer Card design in
[sbabcoc/ReplicApple2Plus](https://github.com/sbabcoc/ReplicApple2Plus/blob/main/TRANSFER-CARD.md),
which specifies an invented card to that depth; its negative clauses ("RESET
does not clear the stash, rewind the reader or empty the print spool") are
the part worth copying.

**State.** Four pieces, all of them per-card except the medium: the selected
block (16 bits), the byte cursor into it (`streamOffset`, 0-511), the
per-block write latch, and the selected drive (0 or 1). Each drive's medium
is a `Block512Backing` of its own.

**`$C0n0`-`$C0nF`, device select.** Reads:

| Off | Read |
|---|---|
| `$2` | the next byte of the selected block |
| `$3` | status (below) |
| `$4` / `$5` | the medium's block count, low / high byte |
| `$6` | the selected drive in bit 7; bits 6-0 are 0 |
| others | `$FF` |

Writes: `$0` the block's low byte, `$1` its high byte, `$2` the next byte
into the block, `$6` the drive (bit 7; every other bit of the value is
ignored). **Every other offset is a write the card discards**, and no write
to any offset has an effect beyond those listed.

**The byte cursor.**

- It advances on each `$2` read or accepted `$2` write, modulo 512, so a
  transfer that runs past the end of a block wraps to its first byte — it
  does not step into the next block.
- A write to `$0` or `$1` resets it to 0, **even when the value does not
  change the selected block**: it is the write that resets, not the change.
- A write to `$6` does **not** reset it. Switching drive mid-block keeps the
  cursor where it was, and the next `$2` continues at that offset on the
  other medium.
- It does **not** advance on a read or a write the card declines — an empty
  bay, or a write refused by the latch below. A declined read is `$FF`.
- RESET sets it to 0.

**The write latch.** The ROM decides write-protection once per block, so the
card does too: at `streamOffset == 0`, or on the first accepted write of a
block, the latch takes the medium's current protection; the rest of that
block is governed by the latch and **the notch is not asked again**, so a
medium protected mid-block does not tear the block already promised
(`Block512Backing::writeByteLatched`, bug hunt 2026-11-01). The latch clears
when the cursor wraps back to 0, and on a write to `$0`, `$1` or `$6`.

**Status, `$3` read.** With no medium in the latched bay it is exactly
`$80` — bits 6 and 5 are **never** set on an empty bay, because the ROM's
error tail reads a clear bit 5 as "the bay is empty". With a medium:

| Bit | Meaning |
|---|---|
| 7 | always 0 (set means NO medium — the original encoding, kept) |
| 6 | the medium is write-protected |
| 5 | the **selected block** is past the end of the medium |
| 4-0 | always 0 |

Bit 5 is what lets the driver fail an out-of-range transfer at all. Without
it a read past the end streamed 512 × `$FF` and a write dropped its bytes,
and **both returned CLC "success"** — so a truncated `.hdv`, or a 2IMG whose
header claims more blocks than the file holds, looked to ProDOS like a
healthy volume full of `$FF` (bug hunt 4 #5). The card still answers such a
transfer rather than refusing it: a read gives `$FF` per byte and a write is
dropped. Bit 5 is what the ROM consults; the data path is deliberately
forgiving so a firmware that ignores bit 5 cannot hang.

**Block count, `$4`/`$5` read.** The medium's block count, or 0 when the bay
is empty. **Clamped to `$FFFF`**: an exactly-65536-block (32 MiB) image must
report `$FFFF`, not truncate to 0, which ProDOS reads as an empty volume —
the same lesson, and the same fix, as `SmartPortCard::blockCountByte`.

**Slot ROM.** `$Cn00`-`$CnFF` reads the fabricated page; a read has no side
effect of any kind, so a debugger may read it freely. The card **takes no
`$C800` window** (`takesC800()` stays false — it has no expansion ROM, and
claiming the window would starve the card that serves one, see CLAUDE.md
§ Memory map) and ignores writes to its ROM page.

**RESET** (`onReset`, the slot's RESET line; power-cycle does the same) sets
the selected block to 0, the cursor to 0, the drive to 1 and clears the write
latch. It does **not** eject a medium, clear a dirty block, flush anything to
the host, or change a write-protect state. A mounted volume survives RESET
with its unsaved writes intact, which is what lets the background autosave
own the decision of when they reach the file.

#### HDV / SmartPort synthetic firmware: boot failure

*(2026-10-16)* Both synthetic `$Cn20` boot routines (`ProDOSHardDiskCard`,
`SmartPortCard`) used to park in a `JMP`-to-self when block 0 would not
read — an empty bay, typically. On a //e the autostart scan
(`$FAB4-$FAD2`) stops at the first slot that signs, so an empty HDV or
SmartPort card in slot 7 meant the Disk II in slot 6 was never tried.
They now do what the real Liron firmware does (`roms/liron.rom`
`$E90-$ED3`, i.e. its `$CE90`): `LDX $00 / BNE err / LDX $01 /
CPX $07F8 / BNE err / JMP $FABA` — `$00=0`, `$01=$07F8=$Cn` is exactly
the state the scan leaves when it `JMP ($0000)`s into a slot, and `$FABA`
re-enters the loop, which DECs `$01` and tries the slot below. POM2 adds
one test the Liron does not need: the byte at `$FABA` must be `$A0` (the
scan's `LDY #imm`); on a //c it is `LDA $AC` and on the original Apple ][
not code at all. Otherwise: restore CSW/KSW (after `PR#n` CSW points at
the card), CROUT, Monitor `PRERR` ("ERR" + bell), `JMP $E000` — the
Liron's message path also ends in BASIC. Layout: the HDV card's scan test
fills `$Cn08-$Cn1F` and the message sits at `$CnE3`; SmartPortCard keeps
its `$Cn` page (the gaps are Liron identity bytes) and puts the scan test
in its `$C800` bank at `$CD30`, as a subroutine — on a //c the card window
closes at the first foreign `$C0xx` access, so the Monitor calls are made
from the `$Cn` page, never from `$C800`. On the 32 KB //c and //c+ none of
this runs (the machine's own `$C500` firmware is the controller). Pinned by
`hdv_boot_scan`.

**Trade-off**: mounts `.hdv`/`.2mg` directly (MAME accepts only
CHD/raw), no card-ROM dump needed; cannot execute real CFFA/SCSI
firmware. The ATA-class port now lives as `CffaCard` (below).

Storage shared with `CffaCard` via `Block512Backing.{h,cpp}`: in-mem
image, 2IMG envelope (header+trailer preserved), medium WP,
dirty-block tracking, host-file write-back (on by default since 2026-09-08 — `pom2::mediaWritableByDefault()`; protection is the image's notch), host-folder synth
volumes. Both cards implement `pom2::ProDOSBlockCard` (image-mgmt
iface) so HDV Library / disk-turbo / persistence target uniformly via
`MainWindow::hdvDevice()` (the coordinator's `preferredBlock()`: CFFA
outranks HDV). Also implements `MountableMediaCard` over its two drives
(`bayCount()` = `kDrives`, see Two drives above).

Pinned: `hdv_card_smoke`, `hdv_writeback_smoke` (header/trailer/WP/
opt-in round-trip), `hdv_mass_storage_smoke` (32 MB boundary, 16-bit
block addressing, `.2mg` data-offset ≠ 64). Multi-partition images
(CFFA3000-style) not supported — 1 image = 1 unit = 1 volume.

### CffaCard (CFFA 2.0 — MAME-faithful IDE)

**The taskfile steps across a multi-sector transfer** *(2026-09-08)*.
`AtaBlockDevice::nextSector` is MAME `ata_hle_device_base::next_sector()`:
after every sector of a READ/WRITE the address registers move on (LBA28 with
the carry into the device/head nibble; CHS through the latched 16 × 63
geometry) and the sector count counts down to 0. IDENTIFY does not step
(`advanceRegs_`, derived from the phase on a snapshot restore so the blob
layout is unchanged). Pinned in `ata_block_device`.

`CffaCard.{h,cpp}` + `AtaBlockDevice.{h,cpp}`. **Real 4 KB firmware
dump executed over an emulated ATA chip**, image stored as raw LBA.
Ported from MAME `bus/a2bus/a2cffa.cpp`.

- **`AtaBlockDevice`** — ATA/IDE taskfile subset over
  `Block512Backing`, isomorphic to MAME `ata_interface_device` cs0
  access: `cs0_r/cs0_w(reg)`, 16-bit data register at reg 0.
  IDENTIFY DEVICE ($EC), READ SECTOR(S) ($20/$C4), WRITE SECTOR(S)
  ($30/$C5), INITIALIZE DEVICE PARAMETERS ($91), LBA28 and CHS
  (through the geometry $91 latches, 16 × 63 by default). Unknown
  commands complete with no data phase. DRQ/BSY/DRDY PIO; no DMA/IRQ. Reusable for future Vulcan/Zip/Focus. Pinned:
  `ata_block_device`.

  **Gotcha**: CFFA firmware sizes partitions from IDENTIFY **words
  57-58** ("current capacity in sectors"), NOT 60-61 (LBA28 total)
  — leaving 57-58 zero ⇒ "Could not boot partition 1 / Err $28"
  (firmware `$CD35-$CD52` reads $C0n8/$C0n0 for words 57-58).
  `fillIdentify` sets 57-58 = 60-61 = total, word 53 bit 0 (current
  fields valid). Debug: `POM2_TRACE_CFFA=1`;
  `tests/cffa_boot_dump --image X --slot N`.

- **`CffaCard`** — `SlotPeripheral + ProDOSBlockCard`. Decode mirrors
  `a2cffa.cpp`: `read_c0nx/write_c0nx` ($C0nX) drive ATA taskfile
  with 8↔16-bit latch ($C0n0=high byte, $C0n8=low byte+commit;
  $C0n3/$C0n4 toggle EEPROM WE); `read_cnxx` ($CnXX) → `rom[off +
  slot*0x100]`; `$C800` shared expansion, writes WP-gated. Real
  firmware presents `$Cn07=$3C` → **F8 Autostart boots natively** (no
  GUI shortcut).

- **ROM**: user-supplied `roms/cffa20ee02.bin` (6502) /
  `cffa20eec02.bin` (65C02), 4096 B exact (CRC `3ecafce5`/
  `fb3726f8`); plug-time probe picks variant matching CPU. Card type
  hidden from Slot Config when absent. Source: dreher.net
  `Run6_CDROM.zip` (`Firmware/V2.0/`).

- **Image**: `.hdv`/`.2mg` raw LBA (compat preserved). CHD backing is not
  implemented and is closed as out of scope in the standing decisions.
  Mounts via HDV Library.

- **RESET reaches the drive, and nothing else** *(2026-11-29,
  [audit](docs/audits/reset-wiring-2026-11-29.md) § 2)*. [B] CFFA 2.0B
  schematic: edge pin 31 → JP1 "Reset Enable" (factory-installed, manual
  2.11 Table 1) → IDE pin 1 / CF pin 41, so `onReset()` resets the
  `AtaBlockDevice`. [B] The CPLD has no reset input (manual 2.11 Listing 1:
  every flip-flop `CLRN = PRN = VCC`), so the EEPROM write-enable latch
  `CONFIG_ALLOW_WRITE` — set by `$C0n3`, cleared by `$C0n4` — **survives a
  Ctrl-Reset**, and so do the two SN74HCT373 data latches (no clear input).
  `onPowerCycle()` re-protects the EEPROM ([B] ATF1502ASV data sheet § 4,
  registers initialised at power-up; [F] only if the shipped `.jed` set the
  power-reset option — POM2 keeps "protected"), zeroes the latches ([F]
  stand-in), then calls `onReset()`. [D] MAME `a2cffa.cpp` `reset_from_bus`
  @ mame0287 re-locks the EEPROM on every reset; POM2 did too until this
  date — overruled by the CPLD source, do not re-align. Not modelled: JP1
  removed, and the soft-unlock window is wider than the CPLD's
  `$C800-$C81F` (a separate matter).
- **The drive's post-reset taskfile is ATA-2's** *(2026-11-29)*. [B] ATA-2
  X3T10/948D rev 4c § 8.1.1 g / § 8.2.1 g: Sector Count 01h, Sector Number
  01h, cylinder 0, Device/Head 00h; § 8.1.1 h + Annex A.4: Error 01h
  (diagnostics passed, no device 1). POM2 left SC 0, SN 0, D/H `$A0` before.
  One `reset()` serves power-on, RESET- and SRST, and puts the default 16 × 63
  geometry back on all three ([B] § 7.2; SanDisk CF manual § 5.1.17 — CF cards
  revert on SRST too; [F] an ATA-3 drive "may" keep its `$91` geometry). The
  member initialisers of a never-reset `AtaBlockDevice` are unchanged (SC 0,
  D/H `$A0`): every mount (`loadImage`, `adoptImage`, `loadImageFromBytes`),
  eject and cold boot resets the device, so a guest only meets them on a
  card hot-plugged with no medium.

Pinned: `cffa_card_smoke` (ROM-gated); the reset rules in
`card_snapshot_state` (EEPROM latch and '373 kept by `onReset`, cleared by
`onPowerCycle`) and `ata_block_device` (post-SRST taskfile + geometry). MAME
cross-check ([D]): `mame apple2ee -sl7 cffa2 -hard1 <img>` (romset
`~/mame_roms/cffa2/`).

### SmartPortCard (//e Liron-class)

**The chain is the cable's** *(2026-11-07)*. [B] Apple IIc Technical
Reference, SmartPort; [C] the Liron's INIT scan at `$CE00`: the host numbers
the drives ON THE CABLE 1, 2, 3… in cable order, and the numbers hold until
the next bus reset. A bay set to "(empty)" is no drive, so it is not on the
cable and the drives behind it take the next numbers — there is no hole.
`chainLength()` / `bayForChainNumber()` latch that numbering at the first
guest access after a reset (the firmware's INIT follows the reset). A drive
plugged later stays unnumbered until the next reset; one unplugged since
answers `$28` at its old number (on the //c bus, `SmartPortBusUnit::present`
false: BADUNIT, where the silicon's host would time out — [F] the exact
error). The numbers never move under a transaction. STATUS unit 0, the
ProDOS decode (`$43` → chain position), the `$C0n0` select, the SmartPort
dispatch and the //c bus binding all go through it. A drive with no disk is
on the cable and answers offline. The CFFA3000 is not a chain: its eight
devices are fixed slots (`compactsChain()` false). Pinned by
`smartport_unit_visibility`.

**Eight bays, a configurable unit count** *(2026-09-08, after A2retroNET —
the A2Pico firmware that presents up to eight 32 MB volumes as one
SmartPort controller)*. `kMaxUnits` is 14 since 2026-09-27 (8 before);
`unitCount()` (an even count from 2 to 14, `setUnitCount`, default **8**
since 2026-09-11 — `kDefaultUnits`; 2 before — persisted as
`smartport_slotN_units`) is what
the card **answers for**: STATUS unit 0's device count, the SmartPort unit
range the $CE00 engine accepts, `bayCount()` for the media rows. Units 0/1
stay ProDOS's drive 1/2 of the slot; units 2+ only exist for the guest
through the SmartPort STATUS enumeration, which ProDOS 8 2.4+ performs on
a `$Cn07 = $00` card (the real Liron dump's identity, so `roms/liron.rom`
must be present — the `$01` block-device stub is never enumerated past
drive 2) and remaps onto empty slots: with eight units in slot 5, ProDOS
2.4 lists S5 D1/D2, S2 D1/D2, S4 D1/D2, S1 D1/D2. Snapshot v3 carries
eight per-unit records; a v1/v2 blob's two still load and the other bays
are reset. The panel draws `unitCount` rows and offers the count next to
the slot. Pinned by `smartport_eight_units` (boots A2DeskTop's 800K image
off unit 0 with seven synthesised volumes behind it, reads DEVLST off the
main bank as the boot runs: eight devices at 8, two at 2). Snapshot v4
carries fourteen per-unit records (v3 eight, v1/v2 two).
The legacy streaming registers obey the same count: `$C0n0` unit-select
folds on `unitCount()`, not `kMaxUnits`, so no bay outside `bayCount()` is
reachable (`smartport_unit_visibility`, with the positive control that
raising the count to 4 makes bay 3 reachable). History: CHANGELOG
2026-09-09 (bug hunt #12).

`SmartPortCard.{h,cpp}`. Slot-plugged Apple "Disk 3.5 Controller
Card" (Liron / 670-0186) for //e / II+ / II / //c. Default slot 5.
**Block-level, no IWM** (same synthetic-block divergence as HDV).

**Device-select protocol** (`$C0nX`):
```
$C0n0 write  unit select (value mod unitCount())
$C0n1 write  block LO byte
$C0n2 write  block HI byte
$C0n3 read   next byte (auto-incr 512 B)
$C0n3 write  next byte INTO current block (WB-gated)
$C0n4 read   status: bit7 = no disk, bit6 = WP, bit0 = latched I/O error
$C0n5 read   STATUS block-count LO (ROM driver reads via LDX)
$C0n6 read   STATUS block-count HI (ROM driver reads via LDY)
$C0n7 write  SmartPort-call param push (cmd, then 10 param-list bytes)
$C0n9 read   SmartPort result stream (STATUS payloads, READ data)
$C0nB/C read result count lo / hi
$C0nD read   WRITE push-page count (2 → 512 bytes expected on $C0n3)
$C0nE write  SmartPort BEGIN · read = EXECUTE (returns error code)
$C0nF read   post-stream error re-poll ($27 after a failed WRITE commit)
```

**`$C0nF` reports this call's outcome and nothing else** *(2026-09-09, bug
hunt #15)*. The card has two front doors on the same units: the ProDOS
driver (`$Cn0A`) latches failures in the legacy `ioError_[unit]`, which
only a `$C0n0/1/2` register write clears, and the `$CE00` SmartPort
handler writes none of those and ends with `LDA $C0nF` on *every* path.
So the re-poll is gated on `spPushPages_`, non-zero only in the WRITE
branch — the one branch that arms a stream, and it clears `ioError_` for
its own unit first — and a failed ProDOS read cannot poison a later
SmartPort call. Pinned by `smartport_call_error_isolation` (real 6502
through the firmware). The DIB
is a UniDisk 3.5's (type `$01`, subtype `$00` — UniDisk 3.5 #5; an HDV is
type `$02`, `$20`). `$40-$45` return `$01` (`$CC5B` `CPX #$0A`). FORMAT/INIT
still skip the parameter-count check.

**SmartPort-protocol dispatch ($Cn0D, 2026-07-12).** Real SmartPort call
convention — `JSR $Cn0D / DFB cmd / DW paramList`, error in A + carry,
return address bumped 3 — served by a 168-byte 6502 handler at **$CE00**
in the card's $C800 bank (`buildC800`): it saves ZP $42-$45, collects the
cmd + first 10 param-list bytes through $C0n7, EXECUTEs via $C0nE, then
moves data guest↔device ($C0n9 pull / $C0n3 push). Commands: STATUS $00
(unit 0 controller status; per-unit general status + 24-bit block count;
statcode $03 = 25-byte DIB named "DISK 3.5" (3.5") or "POM2 HARDDISK" + type $01 3.5"/$02
disk, subtype `$00`/`$20` — UniDisk 3.5 #5 / not-removable HD, no extended
bit), READ $01, WRITE $02 (through the legacy commit machinery → real
error latching), FORMAT $03 (no-op success on a block store), CONTROL $04
(code 0 reset and code 4 EJECT — accepted, the disk stays in the bay),
INIT $05. The unit-0 controller status sets bit 6 of byte 1 ("no
interrupt", TN SmartPort #2). Errors per the ProDOS/SmartPort set: $01 bad
cmd (incl. `$40-$45`: the dump's `$CC5B` `CPX #$0A`), $11 unit 0 on any
call but STATUS/CONTROL/INIT, $1F CONTROL codes 0/1 to unit 0 (the
controller's interrupts — this card has none), $21 bad status/control
code, $27 I/O, $28 no device, $2B write-protected, $2D bad block, $2F
offline. STATUS code $05 on a 3.5" unit is the UniDisk 3.5's 8-byte status
(all zero). The caller's parameter count is **not** checked: the Liron
firmware never reads it — it sends its own from the table at `$CDE3`.
`$C0` is the Apple 3.5 Drive (IIgs, IWM in the host), not this card.

**The oracle is the real firmware** *(2026-10-24)*. `smartport_liron_parity`
puts the same 44 SmartPort calls to this card and to `LironCard` — the
Liron EPROM over the bus to `SmartPortBusDevice` — and compares A, the
carry and the returned bytes. What the firmware decides on its own (unit
0, the command range, the chain length, the parameter count) is ground
truth there; what the drive answers comes from POM2's responder, held to
the Apple IIc Technical Reference's Protocol Converter chapter ("UniDisk
3.5" notes; Brutal Deluxe's `iwm_protocolconverter.pdf`). Two divergences
are kept and pinned: the controller's interrupt byte (`$40` here, `$00` from
the Liron) and an INIT addressed to a drive (the firmware passes it on and
reports the drive's answer; `$28` here). That manual gives the general
status bits 2 and 3 as "0 = protected", "0 = format allowed"; the IIgs
Firmware Reference and both models here use 1.

The entry itself is `BIT $CFFF` **then** `JMP $CE00` (2026-08-14), which is
what the real Liron firmware does and is load-bearing on a //e: with
SLOTC3ROM off (the default) any read in `$C300-$C3FF` latches the MMU's
INTC8ROM flip-flop, and `$C800-$CFFF` then answers from the *internal* ROM
instead of the slot's expansion bank (`Memory::memRead`, MAME
`apple2e.cpp:c300_int_r`). The 80-column firmware reads `$C3xx` constantly,
so a bare `JMP $CE00` regularly fetched motherboard bytes and ran them as
the SmartPort handler. `$CFFF` clears INTC8ROM and releases the expansion
owner; fetching the `JMP` at `$Cn10` re-claims the window for this slot
(`SlotBus::slotRomRead` latches the owner on any access to the slot page).
Pinned by `liron_smartport_dispatch` (runs the whole matrix through a
real 6502, synthetic AND real-ROM identity passes).

**Real Liron ROM (`roms/liron.rom`, optional).** The BMOW/Yellowstone dump
of the real controller firmware (4 KB: per-slot $Cn00 page at `slot×256`,
$C800 bank at 2048 — see the `liron-rom-dump` memory + CLAUDE.md § //c+
MIG). When present on a slot-having machine, `loadLironRom` re-bases the
slot page on the real dump — authentic identity `$Cn07=$00` (SmartPort
class), `$CnFB=$00`, `$CnFE=$BF`, `$CnFF=$0A` (the real fixed ProDOS
entry `$Cn0A` the DIX fix documented) — and overlays the HLE entries on
top ($Cn00 boot, $Cn0A→$Cn50, the $Cn0D-$Cn12 dispatch stub, $Cn20-$CnE2
driver block): the real firmware's IWM/UniDisk code cannot run without the
drive-side 65C02. The overlay stops at `$Cn12` — where the stub ends — so
the dump's own `$Cn13-$Cn1F` survive.
**Never loaded on //c-class** (plug-site gate on `noPhysicalSlots`): the
on-board $C500 stub keeps the synthetic `$Cn07=$01` so the //c boot scan
never SmartPort-enumerates it (project_iic_smartport_boot).

Per-unit `streamOffset_` (one per unit, `kMaxUnits` = 14) wraps every
512 B; unit-select latches `activeUnit_` and resets stream offset.

**Slot ROM** (`buildRom`, 256 B with slot baked in):
```
$Cn00     JMP $Cn20              (boot vector)
$Cn01     $20                    ProDOS signature byte
$Cn03     $00
$Cn05     $03
$Cn07     $01                    ProDOS non-removable block device
                                  (NOT $3C — that is the Disk II marker;
                                  see "Stub fixes" below)
$CnFC-FD  $00 $00                size in blocks: $0000 = ask STATUS
                                  (as the real Liron page)
$CnFE     $1F                    features/units mask: format+read+WRITE+
                                  status, 2 units (was $13, then $17)
$CnFF     $50                    driver entry offset
$Cn0A     JMP $Cn50              (real-HW driver entry, see below)
$Cn0D     BIT $CFFF              SmartPort entry: drop INTC8ROM first…
$Cn10     JMP $CE00              …then into the $C800-bank handler
$Cn20-..  boot (load blk 0 of drv 1 → $0800)
$Cn50-..  ProDOS driver (dispatch; STATUS and FORMAT/bad command
          jump to $CD10 / $CD60 in the $C800 bank)
$CnE0-E2  spare (the old boot-failure halt; boot failure is now
          the $C800-bank scan test, see § boot failure)
```

Driver maps the ProDOS `$43` unit byte to a bay through `$CD80` in the
card's `$C800` bank — the Liron's own decode ([C] `roms/liron.rom` `$CC1E`):
bay = D + 2 × (slot bits of `$43` ≠ the card's slot), so ProDOS's slot-2
mirror of units 3-4 reaches them (2026-10-25; bit 7 alone listed one
image twice). Write probes `$C0n4` bit 6 first; returns `$2B` (WP) without
touching memory if WP. STATUS tests only bit 7 (no media → `$28`); a
locked bay still returns the block count, so ON_LINE names it.

**`$Cn0A` real-hardware entry.** The Apple Disk 3.5 / Liron firmware exposes
its block driver at a *fixed* `$Cn0A`; software that bypasses the `$CnFF`
indirection hardcodes `JSR $Cn0A` with the same `$42-$47` ZP params —
French Touch **DIX** (`boot_unidisk.a`: `modread JSR $C50A`) streams its
menu and demos into Language-Card RAM this way. POM2 synthesises its
dispatch at `$Cn50`, so `$Cn0A` holds a `JMP $Cn50` (additive; `$CnFF`
stays `$50`). Pinned by `smartport_unidisk_entry`.

**Per-unit storage**: each `SmartPortUnit` owns its bytes. The
HDV-flavoured `SmartPortHdvUnit` wraps `Block512Backing` (2IMG/dirty/
WP/write-back for free). Per-unit settings persist as
`smartport_slotN_unitK_{type,path,writeback}`. Card implements
`MountableMediaCard` over its `unitCount()` units (`bayCount()`).

**One write-protect rule per card** (2026-09-07, TODO.md R1 settled). A unit
is write-protected when its medium is **or** when write-back is off — the
contract `SmartPortUnit.h` declares, the one `SmartPort35Unit` answers
through `Disk35Image`, the one `SmartPortHdvUnit` answers (its `writeBlock`
refuses like the 3.5" does), and the one `DiskImage` answers for the Disk
II. The HDV-class *cards* (`ProDOSHardDiskCard`, `CffaCard`) keep their
documented in-session-writable policy — a different card, a different rule,
stated.
Pinned by `smartport_mixed_units_smoke` (both units, both toggle states, same
answer) and `media_contract` (the three leaves, both SmartPort wrappers, and
the Disk II / HDV cards; `Block512Backing::isWriteProtected` is the
documented non-fold).

**Boot wiring**: a library click (or CLI insert+boot) routes 3.5"/HDV
to the primary `SmartPortCard` and `controller->bootFromSlot(card->
getSlot())` on every profile that has one — including //c-class
(built-in slot 5).

Pinned: `smartport_card_smoke`, `smartport_mixed_units_smoke`.

### //c-class on-board SmartPort (3.5" + HDV boot)

> **`project_iic_smartport_boot`** — the working name this body of work
> carries in code comments (`SmartPortCard`, `Memory`, `MainWindow`) and in
> `TODO.md`. It refers to this section; there is no tracker behind it.

Three paths, by ROM:

- **32 KB //c (rev 0/3/4) — the machine's own firmware, since 2026-09-01.**
  Its bank-0 `$C500` page is the disk controller firmware (the Liron's, byte
  for byte: `$C88C` in bank 1 ≡ the Liron's `$C806`), and it talks to the
  rear-port drive as an intelligent SmartPort device over the disk port.
  `IIcExternalSmartPort` answers that bus for the units of the built-in
  slot-5 card — see [§ The //c external 3.5" port](#the-c-external-35-port-iicexternalsmartport).
  Nothing is punched over `$C500` while a unit holds media
  (`IIcClassProfile::servesExternalSmartPort`): the firmware enumerates the
  drive, ProDOS lists `S5,D1/D2` next to the internal `S6`, and
  `bootFromSlot(5)` jumps into the real page and boots through it. Pinned
  `iic_external_smartport`.
- **//c+ — the machine's own firmware and shared IWM.** Its ROM probes the
  external SmartPort bus at reset, including HDV units. The Sony mechanisms
  retain their IWM/MIG path; external SmartPort devices use the protocol
  responder. `bootFromSlot(5)` takes the reset path rather than jumping
  directly into `$C500`, which does not discover the rear device when entered
  outside the ROM's boot scan.
- **16 KB //c (rev 255) — the host-served stub.** The
  16 KB dump has no 3.5" firmware at all. The **same
  `SmartPortCard`** as //e is built into slot 5 and its `$Cn00` page is
  punched through the forced INTCXROM. Why not faithful IWM/Sony there:
  the real //c-class masks all slot ROM → a normal card's `$Cn00` is
  invisible; and MAME models no 3.5"/SmartPort on the plain //c.

**Mechanism** (the stub path):

- **ROM hole** (`Memory::memRead`, //c-class INTCXROM branch):
  `$C500-$C5FF` (bank 0) returns `slots.slotRomRead(addr)` instead of
  internal ROM **iff** `iicSmartPortArmed_`, the machine is not serving the
  external SmartPort bus through its own firmware, AND
  `slots.peripheral(5)->exposesIicOnboardRom()` (unit holds media).
  Bank 1 handled earlier by `internalRomRead` → hole is bank-0 only
  (preserves //c+ alt firmware's `$C500` data).

- **"Armed" gate — critical subtlety** (`Memory::setIicSmartPortArmed`).
  The stub MUST NOT be visible during the //c ROM's own autostart:
  real //c rev0/3/4 keeps its SmartPort firmware at `$C500`, and a
  booted ProDOS calls into `$C5xx` entries the real firmware provides
  but the stub does not. Substituting the stub corrupts a
  multi-device boot (Disk II in slot 6 + media in on-board SmartPort)
  → "garbled Apple //c banner". So `bootFromSlot` **arms** (explicit
  GUI/CLI boot only) and every `coldBoot/softReset/hardReset`
  **disarms**. Net: normal reboot always sees real `$C500` firmware;
  on-board SmartPort boots only via Library / Slot Config "Boot".
  Trade-off: persisted SmartPort media doesn't auto-reboot.

- **Device-select** (`$C0D0-$C0DF` = slot 5) never masked — block
  stub's `$C0D0-$C0D4` protocol already reaches the bus.

- **Stub fixes** (`SmartPortCard::buildRom`): `$Cn07` = `$01` (ProDOS
  non-removable block device), NOT `$3C` — `$3C` is the Disk II
  marker and made //c treat slot 5 as a second Disk II. ProDOS STATUS
  call (cmd `$00`, routine at `$CD10` in the card's `$C800` bank) returns block count in X/Y via
  `$C0n5/$C0n6` so ProDOS ONLINE / BITSY size it correctly.

- **Routing** (`MainWindow`): `routeMount35` uses SmartPort on all
  profiles; `routeMountHdv` + `ensureHdvCardForBoot` send //c-class
  HDV to slot-5 SmartPort (`SmartPortHdvUnit`), **never** cffa/hdv
  slot card (masked, unbootable). Profile //c gains a `smartport35`
  built-in at slot 5; //c+ already had one.

Pinned: `iic_onboard_smartport_smoke` (armed ROM-hole gating + block
I/O via `Memory`); the `test_iic_dual_boot_trace` probe (headless diagnostic for
the garble; `--target probes`, not a ctest). See `project_iic_smartport_boot`.

### 3.5" mechanical sounds

`Sony35Drive` carries `FloppySoundSink* sound_` set by
`EmulationController` to the 3.5" `FloppySoundDevice` (`floppy35`, a
second instance next to the Disk II's `floppy525`, wired to all three
built-in Sony drives and, through `LironCard::setFloppySound`, the Liron's)
— its own 3.5" sample set and its own `_35` volume/mute/pan keys.

**Cycle stamping**: `seekPhaseW(phases, emuCycles)` takes
CPU-cycle counter at strobe edge. `SmartPortHub::onIwmPhases`
forwards `IWMDevice::emuCycles()`. The LSTRB rising edge fires
`strobeWriteRegister(regSelect())`; the register cases (Sony GCR
map, see `Sony35Drive.cpp` header) are:
```
0x0  DirNext    directionIn_ = false (step toward cyl+1)
0x1  StepOn     moved && sound_->step(track_, lastStrobeCycle_)
0x2  MotorOn    if (!motorOn_) sound_->motor(true,  hasDisk)
0x3  EjectOff   no-op (MAME)
0x4  DirPrev    directionIn_ = true (step toward track 0)
0x6  MotorOff   if ( motorOn_) sound_->motor(false, hasDisk)
0x7  EjectOn    queue write-back (sink); completeEject() → sound_->latch(false)
                 only once it lands (or inline with no sink)
```
`moved` gates so head bumps at track 0 or 79 don't click. Motor
transitions edge-only.

`EmulationController::mount35/eject35` call
`drive->emitInsertClick(true/false)` after `notifyMediaChange()`, which
forwards to `sound_->latch(inserting)` (lid close / open on the Virtual ][
bank, the MAME click otherwise).

### ProDOS host folder

`prodos_folder/`. `ProDOSVolume` synthesises a ProDOS volume (guest-writable in RAM; persisting back to the folder stays an **opt-in** — the one medium that did not turn writable by default on 2026-09-08, because syncing a guest DELETE into someone's real directory is a different hazard from touching an image file).
Blocks 0-1 boot (zeroed), 2-5 vol-dir key + 3 ext (51 entries max),
block 6 onwards bitmap (one block per 4096 volume blocks), followed by data
and file indexes. The volume limit is 65535 blocks.

Scope: recursive directories, ≤ 51 root entries (the ProDOS root limit),
seedling/sapling/tree files up to the 24-bit EOF limit (16 MiB minus one).
Both build and decode support all three. Type from extension (a `.bas` gets aux `$0801`, the
address BASIC.SYSTEM writes) or from a CiderPress `NAME#TTAAAA` tag;
filenames sanitised to `A-Z/0-9/.`, a collision keeping its known extension
(`hello.bas` + `hello.txt` → `HELLO` + `HELLO.TXT`) before falling back to
`.1/.2`. Tree files use a master index and one sapling index per 256 data
blocks; import keeps total staged payload bounded by the volume capacity.

Wiring: HDV slot 5 panel's Library shows `[host folder] prodos_folder/`
entry. Click → `buildVolumeFromFolder` →
`ProDOSHardDiskCard::loadImageFromBytes`. **No auto-boot** — user
boots ProDOS elsewhere, then `/HOST/` appears as slot 5 drive
(`CAT,S5,D1`). Guest writes land in RAM; with write-back ON they decode back into the folder on eject/quit — host files edited AFTER the mount are preserved (mount-time stamp carried in `PendingWriteBack`), never silently reverted to the snapshot. Pinned:
`prodos_volume_smoke`.

The build copies host modification time into both ProDOS file dates and maps
host read-only mode to ProDOS access `$01` (otherwise `$E3`). Type and aux
type already round-trip through extension or `#TTAAAA` names. The panel's
opt-in TXT mode converts only type `$04`: host LF/CRLF to guest CR, guest CR
to host LF. The mode is captured with each mounted backing so changing the
checkbox only affects the next mount. On write-back, a host-newer file is
kept; a differing guest version is written under `.pom2-conflicts/`, with a
numeric suffix if another distinct guest version already exists. That hidden
tree is excluded from the next volume scan. The synth persistence label
describes pending guest edits, not the state of external host files.
This uses a portable filename contract: plain extensions only for type/aux
pairs they uniquely represent, `NAME#TTAAAA` for every other pair. No platform
extended attributes are needed. The conflict test is intentionally conservative:
mtime newer than the mount stamp plus different bytes produces a volume copy,
even when the guest did not edit that particular file. This favors retaining
data over guessing the two sides' intent; `.pom2-conflicts/` needs manual
review and guest deletions are not mirrored.

**The volume has free blocks, and the mount stamp is refreshed** *(2026-09-07)*.
Two defects that together made a host folder read-only in practice while
presenting itself as writable:

* The bitmap marked **every** block within `total_blocks` as used, so ProDOS
  reported zero free blocks and the guest got DISK FULL for a two-block file
  on an otherwise empty volume. The build now adds bounded slack
  (`slackBlocks`, `ProDOSVolume.cpp`): 10 % of the content, at least 64 blocks
  (32 KB) and at most 4096 (2 MB), given back first if it would push the
  volume past `kMaxVolumeBlocks`. It is usable rather than decorative because
  `decodeVolumeToFolder` walks the directory graph and writes back every
  seedling/sapling entry it finds, whoever created it, and the volume
  directory is always 4 blocks / 51 slots regardless of how many are filled.
  It is bounded rather than generous because the image is a RAM allocation
  carried in the snapshot payload.
* `mountTime_` was set once at load. The *flush* path leaves the medium
  mounted, so after the first flush the files it had just rewritten were
  "host-newer" and the guest's SECOND save was preserved away as if the user
  had edited behind POM2's back. `Block512Backing::saveDirty` re-stamps the
  volume with the commit's own timestamp on every synth flush — a failed one
  too, since a half-finished pass leaves the files it did write host-newer.

Also: symlinks pointing out of the served folder are refused, and Windows
device names (`CON`, `AUX`, …) are rejected by `isHostSafeProDOSName`.

**Refusing a name on the way OUT is too late** *(2026-09-07)*. The device-name
filter ran on decode only, so a host `aux.txt` was published to the guest as
`AUX`, the user edited it, and the write-back refused the name and returned
`ok == true`: an edit lost with no error anywhere. The steering now happens on
the way **in** — `sanitiseProDOSName` (`ProDOSVolume.cpp`) appends an
`X` to any DOS device stem (`isDosDeviceStem`: `CON/PRN/AUX/NUL`, `COM1-9`,
`LPT1-9`), so the file enters the volume as `AUXX` and round-trips.

**A guest name that starts with a period leaves under an escape**
*(2026-11-06)*. [B] ProDOS 8 TRM § 2.1 — a filename "must begin with a
letter" — is the MLI's rule, not the directory's, and [C] A2osX 0.95 keeps
`/ROOT/.PROFILE` (the one entry of its release image's 238 that does not).
The host must still not receive a dotfile (`.git`, `.bashrc`, and a scan that
hides them), and the decode used to count the entry as lost data: every save
of a folder holding one failed, naming a file the user could not rename. It
now leaves as **`%2ePROFILE#040000`** and comes back as `.PROFILE` — the
escape of the convention the tag comes from ([B] CiderPress II manual,
§ NAPS: `%` + two hex digits, un-escaped for a name that carries its
`#TTAAAA`). Three limits, all deliberate (`hostEscapeLeadingDot` /
`stripHostLeadingDotEscape`, `HostFileTag.h`): it is the ONE escape POM2 writes and reads; a FILE is
un-escaped only when tagged, so a host file somebody calls `%2eNOTES.txt`
keeps the name it always got; a DIRECTORY cannot carry a tag, so there the
prefix alone decides (POM2's own, NAPS does not escape directories). A DOS
device name (`AUX`) still has no host spelling and still fails the save.
Pinned by `prodos_dot_names`, and
checked on the real A2osX image: 213 files decode, rebuild and decode again
with nothing rewritten.

**And a write-back that could not place a file now fails and names it.**
`ProDOSDecodeResult` carries `filesUnsaved` + `unsavedNames`
(`ProDOSVolume.h`); a **legal** ProDOS name the host refuses sets them
and the result is `ok == false` with the names in `error`. A **crafted** entry — `../PWNED`, an embedded
NUL — is still skipped quietly and counted in `filesSkipped`, deliberately: a
hostile image must not be able to jam every future save by making one entry
permanently unsaveable. The decode destination is checked too
(`destStaysInsideRoot`): a symlink, or a path that
`weakly_canonical` puts outside the served root, is refused rather than
followed — `create_directories` used to dereference exactly the symlink the
scan had deliberately hidden. Dotfiles are refused on both sides, so a guest
cannot plant a `.bashrc` or a `.git` in the folder it is served from.

**Two ProDOS entries can want one host name** (2026-08-17, bug hunt 8
round 3). `decodeVolumeToFolder` strips trailing dots before composing a
host filename — legal in ProDOS, awkward-to-illegal on the host — so
`README` and `README.` both came out as `README` and the second write
silently REPLACED the first, with both halves reporting success. The
build path manufactures that pair without trying: `sanitiseProDOSName`
maps everything outside `A-Z 0-9 .` to `.`, so a host folder holding
`README` and `README!` becomes `README` + `README.` in the volume, and
`uniqueName` correctly sees two distinct ProDOS names. The guest can
create both directly too, so the decode is where the guard belongs.
Host names are now reserved per decoded directory (`reserveHostName`),
a clash taking a numeric suffix rather than overwriting, and the
reservation covers THIS pass only — never what is already on disk —
so a repeated write-back stays idempotent instead of accreting a fresh
`.1` on every eject. Subdirectory names go through the same gate.

**The write-back keeps the file type and the aux type** (2026-09-07, ProDOS
bug hunt). An extension names a *type* and nothing else, and the decode used
to compose one regardless: every aux_type came back 0 and every type with no
extension of its own came back BIN. It was not confined to files the guest
changed — a host `PIC#062000` (the tag `buildVolumeFromFolder` parses, and
the name the HGR Paint editor saves under) produced a *second* file
`PIC.bin` on every flush, because nothing on disk was called that, and the
next mount served `PIC` + `PIC.1`. A guest `BSAVE X,A$2000` lost its load
address (the next `BLOAD X` landed at `$0000`); an AppleWorks document
(`$1A`) came back as a BIN AppleWorks no longer listed. `hostNameForType`
(`HostFileTag.cpp`, shared since the host exchange convention) now uses the extension only when the build would
derive exactly that (type, aux) pair back from it and composes the
`NAME#TTAAAA` tag otherwise.

**And the decode finds each entry's source file by replaying the build's
naming pass.** The mapping from host file to ProDOS name is a function of the
directory listing alone — `nameHostDir` (`ProDOSVolume.cpp`) is that pass,
and both sides call it. So for any entry the decode knows which host file it
came from, however lossy the sanitisation was: `README!` → `README.`,
`Hello World.txt` → `HELLO.WORLD`, a third `Foo*.bin` → `FOO..1`. A source
whose derived (type, aux) equals the entry's is written **in place**;
one whose pair differs is the guest's metadata change and is
**renamed** to a host name that carries it — `doc.bin` turned into
an AppleWorks document becomes `DOC#1A0000`, not a second file beside
`doc.bin`. Before the replay the decode composed a host name from the ProDOS
name and, finding no such file, wrote a new one beside the source —
`README.1` next to `README!`, `HELLOWORLD.txt` next to `Hello World.txt` —
and the next mount served both; one more per flush. A file added to the
folder since the mount can shift a collision suffix onto a neighbour: it is
newer than the mount stamp, and the preserve rule refuses to touch it. The
build also keeps a colliding file's known extension (`hello.bas` +
`hello.txt` → `HELLO` + `HELLO.TXT`) before minting a numeric suffix, so the
common collision needs no replay at all. Pinned by
`testTypeAndAuxSurviveTheWriteBack`, `testKnownExtensionSiblingsDoNotAccrete`
and `testLossyHostNamesRoundTripInPlace` in `prodos_volume_smoke`.

**Re-mounting the same folder with unsaved writes re-synthesises after the
flush** (2026-09-07). `StorageCoordinator::mountBlockBytes` takes bytes the
caller built from the folder *before* the command flushes the outgoing volume
into that folder, and used to install them as they were: the flush landed the
guest's save on disk and the machine then mounted the pre-save snapshot over
it. Not lost yet — but that stale volume's next flush rewrote every file whose
bytes differed from its copy, and the mount stamp taken after the flush was
newer than the files it had written, so `preserveNewerThan` protected none of
them: the guest's first save, reverted by its second, both reported as
written. The file-image path has the same hazard and re-reads under the lock
(`Block512Backing::adoptImage`); the synth path now rebuilds from the folder
after a successful same-folder commit, taking the volume name back out of the
image it was handed. Pinned in `storage_coordinator` (the case fails without
the fix).

The decode's `writeFileAtomic` also copies the original's permission bits
onto the temp file before the rename (2026-09-07) — the last member of the
atomic-write family to do so; pinned by `testWriteBackCarriesFileMode`.

### Snapshot

For the current resumable-machine contract, see
[sessions v7](docs/session-format.md). `.pom2snap` and `.pom2session` are
different formats: the snapshot restrictions below do not describe sessions.
Version-specific paragraphs record the steps that introduced each capability;
later versions supersede their original restrictions.

`SnapshotIO`. `POM2SNAP` magic, named 8-byte sections, format shared
with POM1. Captures CPU + RAM + soft-switch display state. **Disk II
deliberately excluded** — would need mounted-image identity + head
position + dirty bits per track.

**Firmware/configuration preflight** (2026-10-17). File-style captures now
write an optional `ENV` section with its own v1 payload. The outer format
stays v2. `MemorySnapshotEnvironment.cpp` records exact bytes rather than a
hash: canonical protected motherboard ROM, internal I/O ROM, normalized
character ROM and the alternate //c firmware bank. It also records memory
mode, character-generator flags, RamWorks geometry and PAL/NTSC. Bus reads
are never used; ROMBANK, paging, selected aux bank and debugger watchpoints
do not affect identity. TransWarp exposes displaced motherboard bytes through
`peekDisplacedRom`, so engaging/releasing its shadow does not change identity.

The file restore stages the entire stream and checks ENV, CPU mode and MEX
semantics before changing live state. Duplicate, oversized, unsupported or incompatible ENV
sections are refused even when placed after CPU/MEM/MEX. `snapshot_environment`
pins preservation of CPU/RAM/MEX, an active DMA claimant and pending beam
events on these refusals. Files without ENV remain loadable with an explicit
warning; their firmware/video compatibility cannot be established. ENV is
identity metadata, not authentication, a whole-configuration manifest, card
firmware identity or a complete session bundle. Rewind omits it entirely.

The trailer itself is written and applied by `MemorySnapshot.cpp`
(`appendSnapshotState` / `loadSnapshotState`, split out of `Memory.cpp`
on 2026-10-24); `MemorySnapshotValidation.cpp` traverses the core layout, bounds RamWorks to
128 coherent 80 KiB banks, validates the selected bank and visits all nine
optional device sections. It skips RAM payloads rather than copying them.
IWM, Sony and No-Slot Clock loaders have a no-commit path; mouse and Zip
expose shared validation gates. The //c profile validates its nested external
port before resetting anything. The port decodes into a detached instance
with no slot bus or host resources, keeping the exact same parser semantics
without touching the live transaction. Direct Memory and port loads also
preflight before applying; a rejected decode leaves RAM, IRQs, video edges,
drive caches and in-flight port state untouched. A defensive file-level
checkpoint remains for unexpected implementation failures, not validation.
`snapshot_preflight` covers each nested failure, truncated frames, geometry
disagreement, repeated valid validation, valid restore and atomic direct
profile/port refusals. This test also runs in the portable CI subset.

**Machine reconstruction and sessions v7** (2026-10-19). `SessionMachine`
builds an isolated candidate from embedded firmware, profile, CPU/memory and
slot records before replacing the live machine. `SessionCards` supplies
additional card construction/validation/wiring. Zip Chip, TransWarp, CFFA/ATA,
Phasor, both Echo+ variants, S.A.M. and 4play are supported. Host-folder
volumes resume as detached block images; `CassetteDevice_Session` embeds
program-tape pulses, cursor and recordings. Live transports, streamed audio
and unsupported cards remain refused. `SessionLoadQueue` routes desktop/API
replacement through the UI owner thread so display, audio and media panels
are rebound together. CLI and browser use the same reconstruction contract;
ordinary startup media/slot settings stay separate from session topology.
`session_machine` is included in the twelve-case portable core subset.

**Block sessions v6** (2026-10-18). `Block512Backing_Session` encodes
nonzero or dirty 512-byte blocks in strictly increasing order (max 65536
blocks per medium, 128 MiB expanded across a session). `SessionIIc` embeds
HDV units in mixed SmartPort chains and both backings of ProDOS HDV cards;
slot ROM identity and canonical runtime replay validate the card before any
live state changes. Background operations and outstanding captured payloads
prevent capture/replacement. Restored backings are detached regardless of
future write policy, so explicit save, detach, background polling and card
destruction cannot write source files. `session_block_media` covers sparse
32 MiB geometry, dirty zero/nonzero blocks, 2IMG locks, malformed records,
partial byte/block transfers and rollback; the browser persistence smoke
also restores a source-free HDV from IndexedDB. Dense archives above the
32 MiB envelope are refused. v7 extends this to detached host-folder volumes
and CFFA/ATA state.

**Writable floppy sessions v5** (2026-10-18). `DiskImage_SessionWritable`
and `Disk35Image_Session` wrap current media in `DMS` records with original
protection/write-enable flags. Dirty capture is allowed without touching the
source. Disk II's WOZ repack runs on a deep copy; the 3.5-inch capture serializer
already operates on immutable backing. Disk II also carries 35 write-framing
records and normalizes runtime path hashes. Detached-media state is separate
from guest write protection: all take-writeback and autosave paths refuse to
submit a detached image, while new writes enter subsequent session captures.
Restore still refuses outgoing dirty host media. The panels show RAM/session
persistence explicitly. `session_writable_media`, `session_snapshot`,
`session_iic` and the Chrome persistence smoke cover the behavior.

**//c sessions v4 and MFM capture writes** (2026-10-18). `SessionIIc`
stages built-in serial, IOU mouse, RGB and SmartPort state on detached devices;
onboard Sony media occupy a virtual archive record, never a physical slot.
`Disk35Image_Session` decodes embedded protected media without file I/O. The
existing MEX sections retain IWM, MIG routing/RAM, ROM bank and external bus
transactions. SmartPort transfer hashes are rebased to the private media name,
so partial reads and WRITE buffers survive. Pending storage work and active
serial transports are refused. `session_iic` exercises all three //c profiles,
source-file removal, byte-identical recapture and failed-restore atomicity.

`Disk35Mfm` shares the existing CRC-checked MFM decoder between load,
projection refresh and write-field discovery. SuperDrive writes replace the
512-byte data field, its CRC and the following clock bit for every valid copy
of a sector, including index-crossing ID/data pairs. Other transitions retain
their exact 125 ns times. Missing sectors fail without synthesizing a track;
this is a block-service write into a capture, not a SWIM implementation.
`moof35_load` checks deleted-data marks, both heads, inner tracks, FLUX reload,
clock continuity, metadata and protection. `disk35_flux_write` retains the
native GCR/atomic persistence coverage.

**Read-only Disk II sessions v1** (2026-10-17). `.pom2session` is a separate,
checksummed container, exposed through `--session-save/load` and the local
`/session/save` and `/session/load` routes. `SessionArchive` bounds and decodes
the envelope; `SessionSnapshot` checks the matching II/II+/IIe configuration,
slot topology and firmware, then stages detached Disk II/media and
Mockingboard/SNES MAX state before the core restore. Disk II clocks and VIA
counters also receive semantic bounds; canonical serialization alone cannot
reject pathological timer values. `SessionFiles` copies under the controller
lock and performs CRC/file I/O outside it. Embedded disks are clean,
physically write-protected non-WOZ nibble tracks, independent of their original
paths. Unsupported devices and outgoing dirty media are refused. See
[session-format.md](docs/session-format.md) for the supported configuration,
wire layout and remaining restrictions. v1 required a matching active machine;
the current loader reconstructs it automatically, including for legacy bundles.
Desktop File-menu and command-palette actions use
`SessionFilePicker` and `MainWindow_SessionFiles`: selection and overwrite
confirmation run without the machine lock, then the controller adapter
executes the operation. Native cancellation does not open the manual path
fallback; errors retain the dialog and path. The GUI does not change the
running/paused mode. Browser builds use upload/download actions instead of
host-filesystem dialogs and offer optional IndexedDB automatic resume.

**Protected WOZ sessions v2**. Version 2 introduced WOZ records while retaining
v1 compatibility; the current writer emits v7. `DWO1` media records carry canonical WOZ bytes, while `DRO1` keeps
the nibble representation. `DiskImage::loadWozBytes` is shared with the
ordinary image loader; neither nested restore nor the canonical media
payload needs a host filename. It retains sparse quarter-tracks, bit timing
and native FLUX transitions. Both file/slot lengths and expanded media
storage are bounded. v1/v2 media records restore as physically protected,
including protection inherited from the host notch. v5 and later writable
records preserve guest protection while enforcing detached persistence.


**The header carries a machine identity** (2026-09-06). The 32-bit word
after `version` was written as a reserved 0 and read back with
`(void)readU32()`, so nothing in a snapshot said WHICH Apple it came
from — while CPU/MEM/MEX all restore unconditionally and
`Memory::loadSnapshotState` never checks `iieMode`. Save on //e
Enhanced PAL, switch to //c, load: PC and 64 KB of RAM land against a
different ROM and memory map, freezing or silently running the wrong
code with no diagnostic. Live rewind was already defended (`applyProfile`
clears the ring), but `--snapshot-load` and the AI server's `/snapshot`
endpoints were not — and a snapshot file is the one artefact users hand
to each other.

The word now holds `pom2::snapshotMachineId(profile)`, an FNV-1a hash of
the profile's canonical PERSISTENCE KEY (stable by contract — state.cfg
and `--preset` both carry it — where the enum is appended to and its
order is deliberately not the display order). `EmulationController::
machineId()` carries the live value, set by `applyProfile` next to
`setVideoStandard`; the CLI and AI-server load paths compare it before
touching any state and refuse a mismatch with a message that NAMES both
machines. **0 stays legal on the wire** and means "not recorded": every
snapshot written before this build still loads, and rewind frames record
no identity on purpose (the ring is cleared on a profile switch, so the
check would be dead weight on the hot capture path). This generalises the
targeted mitigation already in `MachineSnapshot.cpp`, where the CPU-mode
byte is read and deliberately discarded because an NMOS blob forcing a
//c's 65C02 ROM onto an NMOS core hits a KIL. Pinned by `snapshot_io_smoke`
(identity round-trip, legacy 0, tampered word) and `system_profile_smoke`
(ids unique, non-zero, reversible).

Two backends share one wire format: the original file backend
(`SnapshotWriter(path)` / `SnapshotReader(path)`) and an in-memory
backend (`SnapshotWriter(std::vector<uint8_t>&)` /
`SnapshotReader(const uint8_t*, size_t)`). The memory backend bumps
the bytes through an internal `std::stringstream` bound to a
`std::ostream&`/`std::istream&` member, so all the section/length
logic is reused verbatim; the writer flushes into the caller's vector
on destruction. `snapshot_memory_roundtrip` pins byte-parity between
the two backends.

`MachineSnapshot.{h,cpp}` is the single source of truth for *what a
state snapshot contains*: `captureMachineState(w, cpu, mem)` writes
the `CPU`/`MEM`/`MEX` sections, `restoreMachineState(r, cpu, mem)`
applies them. Both the AI-control `/snapshot/save|load` handlers and
the rewind ring buffer call it, so the two can never drift. The
restore keeps the security hardening that used to live inline in
`AiControlServer`: the 16-byte CPU-section length gate (crafted-blob
over-read) and the 16 MiB MEX cap (→ `RestoreResult{false,…}` so the
HTTP path still returns 400).

### Recording host input (`.pom2rec`)

*(2026-11-27.)* File ▸ Record input keeps every input that reaches the
machine from outside, stamped with the CPU cycle it was **applied** at, and
File ▸ Play a recording (or a drop, or `POM2 file.pom2rec`) re-runs it on
the machine it started from. Mechanics: `EmulationController_Input.cpp`;
file and session: `InputRecording.h/.cpp`; the hook: `Memory::setInputTap`;
the event type: `InputEvent.h`.

- **Why the cycle is exact.** The machine is deterministic; WHEN an input
  lands is not (the UI writes a key while the worker is mid-slice). While
  recording, Memory's input forwarders (keys, held keys, the three pastes,
  paddles, buttons, Apple keys, Shift/Control wires, the Sirius joyport) and
  `routeHostMouseLocked` hand the input to the tap, and the worker applies it
  at the start of its next slice (`inputSliceLocked`, the first line of
  `runCpuSlice` and of `stepBusMaster`) — an instruction boundary — and
  stamps it with that cycle. A key is up to one slice (4096 cycles) late.
  A playback cuts its slices to end exactly on each entry's cycle. Level
  inputs (a paddle written every frame) are recorded on change only.
- **Also recorded:** the three resets (`EmulationController_Reset.cpp`, each
  with a Locked body the playback calls), and every CPU clock change
  (`applyAcceleratorClock` → `applyClockLocked`): an accelerator or the speed
  menu changes what the Disk II's platter and the beam see. During a
  playback only the recorded changes apply.
- **Clocks the guest reads** (No-Slot Clock, ThunderClock, the Vs drive's
  ProDOS date) go through `pom2::hostLocalTimeNow()` (`HostClock.h`); a
  recording or a playback overrides it with the recording's start second and
  UTC offset plus the EMULATED time since, so a date replays the same bytes
  anywhere. While that clock is in place, its fields are the recording's
  local time carried as UTC, so the clocks' offset arithmetic (a set
  No-Slot Clock, a ThunderClock Time Set) goes through
  `pom2::hostClockToTime` / `hostClockFromTime` — `timegm` / `gmtime`
  instead of `mktime` / `localtime` — and does not depend on the zone or
  the daylight-saving rules of the host that records or plays *(2026-11-29)*.
- **The start's levels.** The session holds no game port and no keyboard
  levels, and a level is only recorded when it changes, so the Start entry
  carries them in its text (*2026-11-29*): `Memory::sdkPaddleState` (paddles,
  PB0-2, Apple / Shift / Ctrl wires) then `appendSdkKeyboard` (key latch and
  strobe, held keys) — the bytes Step Back keeps per frame. The playback
  applies them before it checks the start's fingerprint. A recording made
  before has an empty text and plays on the playing host's levels, as it
  did; no format change (an older POM2 ignores the text).
- **What ends a recording** (at that cycle, saying why, the file then saved
  by itself): bytes coming IN from a peer (`pom2::noteHostExchange`, a
  counter apart from `noteHostIo`: SSC receive, Uthernet, FujiNet),
  `noteChangedByHand`, a disk change (`noteHostMediaSwap`), `noteTimeJump`,
  a profile switch, `bootFromSlot`, quitting POM2 (saved at quit, `main.cpp`,
  *2026-11-29*). Refused at start: a scrub, a card holding
  a host connection, a paste or a cassette playing, a 4play or SNES MAX
  card (they read the host's pads themselves). Step Back is refused while
  one runs.
- **Ended after the fact.** `noteTimeJump` runs AFTER the restore at every
  caller, `noteChangedByHand` after the edit: the machine is no longer the
  recorded one, and after a jump back its cycle is earlier than the last
  entry. So those two end with `machineAlreadyChanged`: the End entry goes
  on the recording's last slice boundary (or its last entry, whichever is
  later), with no closing fingerprint, and the inputs still waiting reach
  the machine as it is without being recorded *(2026-11-29; before, the
  file was refused by its own decoder after a jump back, and failed its last
  check after a change by hand)*.
- **Pastes** are recorded as what the keyboard can take — at most
  4 × `kPasteMaxChars` bytes, cut on a UTF-8 boundary
  (`pom2::recordedTextLength`, `InputEvent.h`) — not the whole clipboard:
  a text over the decoder's 1 MiB limit made the whole file unreadable.
- **Checked.** Every 15 frames (and at the end) the recording stores the
  machine's fingerprint (`machineFingerprintLocked`: cycle, registers, the
  64 KiB CPU view); the playback compares at the same cycle and stops at the
  first difference — or when no instruction ends on an entry's cycle — and
  says where (`inputPlaybackDiverged`). The host is not heard while a
  playback runs, and the CPU worker is parked from the session load to the
  first entry (`playInputRecording`: a slice run in between left the machine
  off the recording's first cycle). Pinned by `input_recording` (a real //e
  session with typing, a paddle and a Ctrl-Reset, played on a fresh machine;
  then one altered key, caught; a recording ended by a jump back and by a
  change by hand, both played to their end; the start's paddle level, with
  and without it stored; a 2 MiB paste; the zone-free clock arithmetic).
- **File:** `POM2INPT`, version 1, the encoded session (`.pom2session`
  payload, disks embedded), then fixed-layout entries (cycle, kind, three
  ints, four doubles, hash, a second count, text). Written unlocked, at stop,
  to `<user data>/recordings/rec-YYYYMMDD-HHMMSS.pom2rec`
  (`pom2::newInputRecordingPath`). Not in the browser build yet.

### Rewind / time-travel

**The slot-card snapshot contract is pinned for every card** *(2026-09-08,
bug hunt #6, TODO G5-2)*. `card_snapshot_contract` loops the catalog and
asserts, per card: blob → fresh card → blob is a fixed point; a foreign or
junk blob leaves the card untouched (a 20 × 20 cross matrix); a truncated or
oversized blob never misparses; and the restored card answers the next 600
bus accesses byte-for-byte like the original, IRQ line included. It found
three: `LironCard`'s own emuCycles counter — the only clock its IWM sees —
was not in the blob, so a rewind restored an IWM whose clock then jumped the
whole rewind depth forward (9.1 ms of a 20 ms frame under `stateMutex`, the
head position thrown away by the plausibility gate); `PhasorCard` rejected
its own blob whenever the mode byte held one of the five un-named values the
address decode can latch (a range check now, `mode <= PH_EchoPlus`);
`IWMDevice::loadSnapshotState` fired its devsel callbacks after restoring
`revStart35_`, and the controller's retarget re-anchored it to `now_`, so a
rewind mid-read resumed at the wrong angular position (the anchor is put
back after the callbacks).
Since 2026-09-16 the ROM-gated cards are also built through
`SlotCardFactory` with their firmware, and every `kCardTypes` key must map
to an entry. Two more: a restore re-points the IWM at a drive, and
`setSony35` flushed the just-restored write window into it — `IWMDevice::
setRestoring` makes the three rebind calls plain rebinds while a loader
holds it (the IWM's own around its callbacks, the Liron's across its whole
restore); and the 68705 loader's `divisor 0 → 1` guard halved the mouse
MCU's timer, the field being a shift exponent (0 = ÷1, the mouse's mask
option). P1c (a longer, `$C0nX`-heavy history over eight seeds) added two:
the Liron syncs SEL into the enabled mechanism after every access too
(`syncHeadSelect`), and the AppleWin mouse no longer clamps the restored
position (POSMOUSE may park it outside the window, as in AppleWin).

Since 2026-10-17 Liron writes `LIR2`, requiring its complete IWM, SmartPort
bus, two mechanism, clock and full media-mask sections. Every section is
validated before reset, wiring callbacks or drive/cache changes. The IWM's
`commit=false` parse validates without a 512 KiB scratch-device copy;
detached bus/mechanism probes validate the remaining nested blobs. LIR1
still accepts the known historical optional-tail boundaries. If its card
clock is absent, the restored IWM's CPU-cycle anchor supplies it. New
truncations and malformed nested magic/lengths leave live state untouched.
`card_snapshot_contract` checks those cases, LIR1 migration and now fails
any catalog hybrid restoration instead of emitting a warning.

`RewindBuffer.{h,cpp}` (storage) + `Rewind_ImGui.{h,cpp}` (UI) +
`EmulationController` transport — the MicroM8-style rewind: continuous
state recording with scrub / step-back / hold-to-rewind-live. The ring
is a `std::deque<Frame>` indexed by `emuCycles`. Pinned by
`rewind_roundtrip`, `rewind_delta`, `rewind_transport`,
`rewind_slot_state`.

**Storage — keyframes + XOR deltas** (`rewind_delta`): a full
`MachineSnapshot` blob is ~175 KB on stock IIe, so storing one per
frame is wasteful. Instead every `keyframeInterval_` (default 120 ≈
2 s) frame is a full *keyframe* and the rest are XOR *deltas* vs the
previous frame — only the changed byte spans, coalesced across gaps
< 16 B. A 30 s ring drops from ~315 MB to ~10 MB. `reconstruct(i)`
copies the nearest keyframe ≤ i and XORs the intervening deltas
forward. XOR is its own inverse, so the same delta serves either
scrub direction. A blob size change (RamWorks bank count) forces a
keyframe — deltas need equal-length neighbours.

**Eviction — rebase-on-evict**: the front is always a keyframe, so the
chain never dangles. Dropping it first promotes the next delta to a
keyframe (`applyXorDelta(front, next)`). Two caps bind, whichever
first: `maxFrames_` (default 1800) and `maxBytes_` (default 256 MiB) —
the byte budget is what keeps RamWorks (~10 MB/frame keyframes)
bounded; it just buys fewer frames of history. One frame is always
kept.

**Capture point**: `EmulationController::workerLoop()` (threaded) and
`tickFrame()` (WASM single-thread), both at the quiescent frame
boundary *after* the CPU budget is spent and the IWM is ticked.
`rewind_.enabled()` is checked before taking `stateMtx`, so a disabled
ring is zero-overhead.

**Transport / threading**: `enabled()` is atomic; every other
`RewindBuffer` method touches `frames_` and needs exclusive cpu+mem
access. The UI restores while the worker is *parked*: the controller's
`rewindBeginScrub()` sets `Mode::Stopped` then `waitUntilParked()`
spins (bounded) on `workerParked_` — set in the worker's Stopped CV
wait — so a restore can't be overrun by the in-flight Running frame
(the Running branch finishes its whole budget before re-checking
mode). `rewindSeek` / `rewindSeekToCycle` restore under the lock;
`rewindEndAndResume(i)` restores i, `truncateAfter(i)` to drop the
abandoned future, then resumes. Every restore calls
`flushAudioForRewind()` (speaker reset) so a time-jump is silent
instead of popping. `rewind_transport` pins all of this against a real
worker thread *and* the `tickFrame` path. The ring is cleared on
`coldBoot` (RAM wipe ⇒ a different machine).

**The ring's stamps are strictly increasing, and that is enforced, not
assumed** (2026-08-23). `indexForCycle` walks the deque and breaks at the
first frame past its target, so one out-of-order frame silently breaks every
seek beyond it and turns `newest - oldest` (the panel's "span" readout) into
a meaningless number. The machine *does* jump back: `rewindEndAndResume` is
only one of the ways it resumes — the toolbar Play button, Machine ▸ Run, the
`machine.run` palette command and the kiosk menu all call
`setMode(Mode::Running)` directly, leaving the abandoned future in the deque
for the next capture to append *behind*. Two guards, at the two layers that
own the two halves:

* `RewindBuffer::capture` drops every frame stamped at-or-after the incoming
  one before appending (`dropAbandonedFuture`, one compare on the hot path;
  a jump back past the oldest retained frame clears the ring so the restart
  is a keyframe, never a delta against a dead timeline). It sits in the one
  funnel every capture goes through, so the invariant also covers a snapshot
  load that forgot its `rewind().clear()` — and callers that don't exist yet.
* `EmulationController` owns the scrub itself (`scrubIndex_`, exposed as
  `rewindScrubbing()`), and `setMode(m != Stopped)` ends it. The truncation is
  deliberately *not* done there: `setMode` is reached from callers that
  already hold `stateMutex` (the Disk II Library's boot buttons), and
  `stateMutex` is non-recursive. Deferring the drop to the worker's next
  capture keeps that path lock-free.

Pinned by `rewind_roundtrip` case 5 (unit: a jump back drops the future,
survivors still reconstruct, a full abandon restarts on a keyframe) and
`rewind_transport` case 6 (a bare `setMode(Running)` ends the scrub and the
ring shrinks then stays monotonic). Both verified falsifiable.

**UI** (`Rewind_ImGui`): Machine ▸ "Rewind". Record toggle, a timeline
slider, |< / << hold / <| / |> / resume transport, history-length
slider (5–120 seconds), and `F6` = hold-to-rewind-live from anywhere (polled in
`MainWindow::render`, survives ImGui capture, no-op when recording is
off). The cursor is the panel's own state; the scrub flag is a *view* of
`EmulationController::rewindScrubbing()`, resynced (`syncScrub`) on entry to
`render` / `beginScrubIfNeeded` / `releaseHold` — a panel that kept its own
answer went on believing it was scrubbing after a toolbar Play, so its next
drag seeked a running machine (the slider visibly did nothing) and a released
`F6` hold resumed from a stale cursor. The ring and machine live in the
controller.

Recording defaults to off (`RewindBuffer::enabled_` and the
`rewind_enabled` startup fallback). Enable **Record** before collecting
history. Ordinary desktop persistence stores `rewind_enabled` and
`rewind_history_seconds`; the latter is converted to frames using the active
profile's refresh rate. The 256 MiB payload budget can retain less than the
requested duration.

**Slot/disk state** (`rewind_slot_state`): `SlotPeripheral` gained
`append/loadSnapshotState`; `DiskIICard` serializes its mechanical +
LSS runtime state (head quarter-track, motor, phase magnets, data
register, sequencer, rotational timing — NOT the media or PROMs), so a
rewind during disk I/O doesn't leave an in-progress read on the wrong
nibble. `MachineSnapshot` writes these as per-slot `SLOTn` sections (n = 0-7:
slot 0 is the //e aux slot, where the Premium SoftCard //e keeps its Z80) **only when
`captureMachineState(includeSlots=true)`** — the rewind path opts in;
the AI-control `/snapshot` file path keeps its documented "disk/slot
excluded" contract (an archival file can outlive a media swap). Restore
routes each section to the card in that slot (a card ignores a
foreign/old blob via its own magic+version) and always tolerates their
absence. On load `DiskIICard` clamps `activeDrive` and re-points the IWM
at the restored head.

**Sound chips** (`rewind_audio_state`): `MockingboardCard` and
`PhasorCard` serialize their `Via6522` + `Ay3_8910` (+ `Ssi263` on the
Sound II variant) register/timer state through the same `SlotPeripheral`
hook — `Via6522::appendSnapshot/loadSnapshot` (25 B; v1 blobs are 24 B,
`portAIn` absent), `Ay3_8910` (34 B),
`Ssi263` (31 B; v1 blobs are 30 B: 5 registers + phoneme playback cursor) — shared across
cards, with LE packing in `ByteIO.h`. So music *and* speech survive a
rewind, not just the speaker flush.

The AY's GENERATORS are the one thing a blob does not carry: tone
phase, the noise LFSR and the envelope step live in
`ay::ChipSynthState`, audio-thread-only by construction.
`invalidateAyTimeline(bool resetChips)` separates the two signals: a rewind
re-anchors the cursor and keeps the generators running (re-seeding would
put every envelope back at the top of its ramp), a card reset or a queue
overflow still re-seeds them. Pinned by `mockingboard_bus_edges`.

**Disk writes** (`rewind_disk_write`): since DiskIICard's snapshot v2
(v6 today) it also carries the writable nibble track buffers
(`DiskImage::append/loadMediaSnapshot`, gated on a loaded,
physically-writable, non-WOZ disk) so a disk WRITE is undone on a
rewind. The rewind delta codec keeps this near-zero until a track is
actually written; the read caches re-derive from the restored nibbles
(`invalidateAllBitStreams`). Read-only / WOZ / empty drives cost one
flag byte.

**Media a rewind cannot undo, and the policy that replaced capturing it**
*(2026-09-07)*. The ring never captures a block device (up to 32 MiB), a 3.5"
image (800 KB) or a writable WOZ (whose authoritative bits live in `wozRaw`, a
different store from the nibble buffers the v2 Disk II media snapshot covers).
Rolling RAM back over a ProDOS SAVE while the volume stayed written is a real
corruption path: the restored directory and bitmap disagree with the blocks on
the disk, and the next allocation cross-links them. Capturing megabytes per
frame was never the answer; the chosen policy is the safe minimum — **a rewind
may never CROSS such a write**. Every one of those paths bumps
`pom2::mediaWriteEpoch()` at the storage leaf (`pom2::noteMediaWrite`,
`Block512Backing.h`, called from `Block512Backing`'s block writes,
`Disk35Image` / `Disk35Image_Bitstream.cpp`, the writable-WOZ paths in
`DiskImage.cpp` / `DiskImageWozFlux.cpp`, `VsDriveProtocol.cpp`, the FujiNet
block writes, and every printer path — `PrinterCoordinator`, `PrinterCard`,
`GrapplerCard`, `CentronicsPrinter`, the SSC and CCS 7710 taps, FujiNet's
printer unit — printed output is irreversible too), and
`EmulationController::noteMediaWrite` compares it at the ring's capture point and
clears the history when it moved, so the timeline restarts *after* the write.
One atomic load per captured frame (acquire, pairing with the release on the
bump: the bump can come from the 3.5" write-back thread or the UI), and it covers write paths that do
not exist yet, because the bump is at the leaf. **Non-WOZ Disk II nibble writes
deliberately do not bump**: those *are* captured, and a rewind is expected to
undo them. What does bump is the floppy autosave's **capture** (since
2026-09-19, [§ Background floppy persistence](#background-floppy-persistence-mediaautosaveh)):
once a track is on its way to the file, the ring restarts after it. Every coordinator mount/eject clears the ring for the same reason —
a host-side media swap makes the recorded timeline a different machine.
**The seek and the resume consult the epoch too** (bug hunt #8, CHANGELOG
2026-09-08): nothing captures while the worker is parked, so `rewindSeek`,
`rewindSeekToCycle` and `rewindEndAndResume` all call `noteMediaWrite()`
first — an eject, a printed page or a deferred 3.5" write-back landing
between two slider drags must drop the ring (pinned: `rewind_transport`
case 11). **Re-enabling Record drops the ring** (`rewind_roundtrip`), and
`capture` **swaps** the scratch and the running blob instead of
move-assigning, so the scratch keeps its capacity (`rewind_delta`).

**What else the 2026-09-07 pass added to the snapshot.** Sixteen fields were
restoring CPU + RAM against devices left on the abandoned timeline:

* **Disk II v4** (`kDiskIISnapVersion`, 4 then, 6 today — v6 added the write framing) carries the
  in-flight **write burst** — `writeBuffer`/`writePosition`/`writeStartTime`/
  `writeLineActive`, variable-length, header + `count` 8-byte flux stamps
  (`DiskIICard::appendSnapshotState`). `lssCycle` was already saved; without
  the burst a rewind during a DOS SAVE punched a hole in the sector, and with
  write-back on that hole reached the `.dsk`. Pre-v4 blobs restore with an idle
  controller.
* **TransWarp v2** (`TranswarpCard.cpp:36`) serialises `displaced_`, the 4 KB
  of `$F000` ROM the card holds while it shadows — the only copy of Applesoft +
  Monitor at that moment. The loader used to re-derive `shadowing_` and a later
  `$C072` wrote stale or zero bytes over the ROM.
* **`Sony35Drive`** and **`Disk35Image`** gained hooks (the IWM already restored
  its FSM, so a //c+ / Liron 3.5" transfer came back mid-cell → I/O ERROR), and
  **`NoSlotClock`** gained one at all: its bit-serial key matcher and readout
  cursor are walked over many accesses, so half a match is a real state.
* **Memory's IOU trailer** grew two bytes at the end, under the same
  grow-at-the-end rule (`MemorySnapshot.cpp`, split out of `Memory.cpp` on
2026-10-24): `vblWasActive`, the edge
  detector behind the //c VBL IRQ (it defaults to true, so a restore taken
  inside the blanking interval re-armed the edge and fired one spurious IRQ —
  the frame sync a //c PAL French Touch demo races against), and
  `iicCardWindow_`, the partner latch of the already-saved
  `iicSmartPortArmed_`. **A tenth byte since 2026-09-09 (bug hunt #13): the
  `$C800-$CFFE` expansion-window OWNER**, `SlotBus::activeExpansionSlot`
  — the slot-side partner of `intC8Rom`, which no section carried (SLOTn is
  per-card state, not the bus latch). A restore whose PC sat inside a
  card's expansion ROM — a SmartPort/Liron driver, the SSC firmware; seven
  cards took the window then, eleven card classes today — fetched the floating bus across the whole 2 KB.
  `SlotBus::restoreExpansionOwner` validates: a blob naming an empty slot
  or a card whose `takesC800()` is false restores as unclaimed. Older
  blobs stop before the byte and keep the live owner. Pinned by
  `mem_paging_latch_snapshot`. (`SlotBus::reset()` keeps the owner unless
  the owner's latch takes RESET — a per-card fact read off each schematic,
  `SlotPeripheral::releasesC800OnReset`; [B] Apple II Reference Manual 1979,
  Fig. 8, the recommended latch has no RESET input. MAME's `machine_reset`
  unclaims it, [D]. See CLAUDE.md § Memory map, `c800_release`.)
* **SmartPort identity**: `SmartPortCard` restored a primed 512-byte write
  block with no media identity, so swapping a bay and rewinding committed the
  old block to the new disk.
* **Below the cards** *(2026-09-09, bug hunt #13)* — the objects nested in a
  card blob or in the MEX trailer are outside `card_snapshot_contract`'s
  catalog sweep, and two broke its rules. `SmartPortBusDevice` recorded an
  INIT addressed to device **0** — the host's own number, which `unitFor`
  documents as "never assigned" and refuses — so the live chain held a
  state its own blob reads back as a truncated id table: after a rewind
  the chain handed out a number it had refused before and answered the
  host's scan `$00` where it had said `$FF`. INIT ignores destination 0
  now. The same loader `assign`ed `rx_` before the reply framing could
  fail with a bare `return 0`, leaving the file's half-received frame on
  an otherwise reset chain; and `Scc8530Device::restoreSnapshot` wrote its
  device-wide header into the members before the per-channel budget could
  refuse the blob (160 of 180 truncations left the hybrid — latent, since
  `WorkstationCard` resets the chip on `false`, but the header promised
  otherwise). Both decode into locals and commit only when the whole blob
  parses. Pinned by `snapshot_partial_apply`. Cleared in the same pass:
  every nested self-delimiting section reports its exact length, every
  `kSnapshotBytes` matches its writer, a 100 KB MEX round-trips on a //c+
  with MIG + external port + No-Slot Clock, a rewind across a DOS 3.3 boot
  and across a Disk II write burst replays byte-identically at 1 M cycles,
  and the media-epoch rule, the SoftCard DMA, the Uthernet sockets and
  `SnapshotIO`'s bounds all hold. Residual, by design: an `IWM2` blob two
  bytes short of its phase tail reads as the pre-tail layout, because
  tail-less `IWM2` blobs really shipped between two commits.
* Four cards now **identify the blob before resetting themselves** (they used
  to `reset()` first, so a foreign blob wiped them mid-transaction, which
  contradicts the contract in `MachineSnapshot.cpp`), and five restores clamp
  values that stalled or spun a device (TransWarp `slowCycles_`,
  WorkstationCard `timerAcc_`/`sccAcc_`, SSC `statusErrors_`/`irqState_`,
  M68705 `reg.S`, the W5100's CLOSED-demoted sockets still advertising
  RSR/FSR). The W5100 also stopped restoring `virtualDns_`, which is a user
  setting, not machine state.
* **Every** snapshot-load path — the AI server's `/snapshot/load`, the CLI's
  `--snapshot-load` and the rewind scrub — now calls `flushAudioForRewind()`
  and re-bases the cassette. Only the rewind path used to.

**Declined, and documented in place**: `Ay3_8910::busOut` (consumed within one
`applyControl`; the VIA's `portAIn`, which *is* saved, already carries what
survives the call) and the keyboard latch / paste FIFO (host input in flight,
and it lives in the wrong lock domain — `Memory::kbMutex`, not `stateMutex`).

**Known gap**: writable-WOZ writes still aren't *undone* — they are only made
un-crossable by the epoch policy above. WOZ originals are typically
write-protected anyway. A clean follow-up if a writable-WOZ workflow needs it.

**The cassette recording follows the rewind** *(2026-10-24, CASSETTE-002)*.
It is not irreversible output like a printout: a SAVE in progress lives in
memory until the tape file is written, so the ring keeps time-travel during
one instead of clearing on every edge. Each frame carries an opaque 64-bit
`sideMark` (`RewindBuffer::capture`, `FrameInfo::sideMark`) — here
`CassetteDevice::recordMark()`: recorded-duration count, cycles since the
last toggle, output level, recording-started. Every restore
(`rewindSeek`, `rewindSeekToCycle`, `rewindEndAndResume`) calls
`rewindTapeTo` after `flushAudioForRewind`, and `rewindRecordingTo` cuts the
recording to that count. The cut-off tail goes to a redo buffer, so a scrub
that goes back and forward again loses nothing; the first new `$C020` edge
drops it, as the machine's own abandoned future is dropped. The next
duration counts the silence the frame was already in. A tape FILE already
written is left alone. Pinned by `cassette_hostile` (device) and
`rewind_transport` (controller, a `LDA $C020` loop).

### 3D voxel view

`Voxel3DRenderer.{h,cpp}` + `Mat4.h` — MicroM8's **"Voxel Cube"** view:
the screen rebuilt as an **upright 4:3 slab** of cubes, orbited by a
camera. Toggle: **Display ▸ Extras ▸ "3D voxel view"** (persisted `show_3d_voxel`).
Pinned by `voxel3d_math`.

**The model (MicroM8-faithful, fixed 2026-05-31)**: each pixel → one
cube of the **same** base thickness extruded toward the viewer on +Z
("Voxel Depth"). Height is **NOT** luminance — that earlier height-field
gave a spiky horror (bright pixels speared into stalactites) and laid
the screen flat on the floor at a catastrophic angle. `colorShift`
(MicroM8's per-colour "Z-axis 3D offset", luminance-weighted, **on by
default**) pops brighter pixels forward for pin-art relief. Column→world
X, row→world Y (row 0 = top), plane a true 4:3 (width 2.0 × height 1.5)
so voxels keep the Apple II pixel shape.

**Two gotchas** worth pinning here:
- **Resolution = native.** `MainWindow` sets `gridW/gridH` from the live
  `display->width()/height()` (280 or 560 × 192) → one voxel per Apple II
  pixel; the old 140×96 visibly threw away half the image. `voxelDepth`
  / `colorShift` are therefore in **cell-height units** (not world), so
  the look is constant whether the source is 280- or 560-wide.
- **Present flip.** `colorTex_` is shown by `ImGui::Image` with v=0 at the
  top, but GL renders y-up → a vertical mirror, same as the 2D NTSC passes.
  The vertex shader pre-flips `gl_Position.y` so the screen reads upright
  (forgetting this inverted top/bottom).
- **Moiré / anti-alias.** Two sources: a `cubeFill < 1` gap leaves a regular
  dark grid that beats against the pixels, and 50k hard cube edges alias with
  no AA. Fix = **contiguous cubes** (`cubeFill = 1.0`, so flat colour fields
  are one continuous slab) **+ supersampling** (`superSample`, default 3):
  render the FBO `ss`× the on-screen size, build a mip chain, and let ImGui's
  `LINEAR_MIPMAP_LINEAR` minify box-average it down. No MSAA resolve needed.
- **WASM perf guard.** That supersampled FBO + 100k instanced cubes is brutal
  on browser/mobile GPUs, so under `__EMSCRIPTEN__` `process()` caps `ss ≤ 2`
  and the FBO ≤ 2048² (it drops the factor until it fits), and `MainWindow`
  caps `gridW ≤ 280` (halves 560-wide DHGR geometry). Native: `ss ≤ 4`, 8192².
- **Mono + per-colour depth** (MicroM8 fidelity). `mono` greys the output
  ("Voxel Cube Mono") while keeping relief. `perColorDepth` swaps the smooth
  luminance depth for a **palette snap**: each pixel picks the nearest of the
  16 lo-res colours (`kVoxelPalette`, a verbatim copy of the private
  `Apple2Display::kLoResPalette`) and takes that colour's brightness → discrete,
  blocky per-colour relief, closer to MicroM8's per-index Z table. The nearest
  search is a 16-iter loop in the vertex shader (per instance, not per pixel).

**Camera.** Left-drag orbits, **middle-drag strafes** (`OrbitCamera::pan`
slides the target across the camera's right/up plane, scaled to world-units-
per-pixel so the grab tracks 1:1), wheel zooms. Defaults frame the slab
nearly head-on (azimuth 0.32 / elevation 0.20 / distance 2.8 / fovY ~40°).

**It's a view-geometry layer, NOT a `HiResMode`.** It consumes the
decoded **colour** framebuffer (any HiResMode / NTSC demod) and
re-presents it as geometry. **It deliberately taps the pipeline *before*
the CrtEffectStack** — `MainWindow` keeps a separate `voxelSrcTex` handle
(= `screenTexture`, or the OE demod output) so the cubes never inherit
scanlines / shadow-mask / barrel warp; CRT glass on a flat screen and CRT
glass smeared over 50k cubes look nothing alike. So the 3D view composes
with every colour mode but is **independent of the CRT effects**. Wired in
`MainWindow::drawScreenImage` just before the final `ImGui::Image`: when
on, `voxel3d_->process(voxelSrcTex, …, viewProj)` replaces the flat blit
(the CRT pass still runs for the flat fallback, then is discarded).

**Renderer** (follows the `NtscPostProcessor` pattern — lazy entry-
point loader, FBO + GL-state save/restore — plus a **depth**
attachment the 2D passes lack): a unit cube drawn `gridW*gridH` times
via `glDrawElementsInstanced`. The vertex shader derives each instance's
cell from `gl_InstanceID`, **samples the framebuffer in the vertex
stage** (vertex texture fetch) for colour, and places the equal-depth
cube; the fragment shader shades per-face via **screen-space
derivatives** (`cross(dFdx,dFdy)`) so no normal attribute is needed
(stays on the single location-0 `aPos` the shared shader helper binds).
WebGL2/GLES3-safe: instancing + VTF + derivatives are core there, no
geometry shader.

**Camera** (`Mat4.h`, header-only, no glm): column-major Mat4
(perspective / lookAt / multiply) + `OrbitCamera` (azimuth / elevation
/ distance → view-projection). Pure CPU, so it's unit-tested
(`voxel3d_math`) — the matrix layout is the classic source of a
black/garbled 3D view, caught off-GPU. The GL rendering itself is
verified by running the app (no golden hash).

Camera interaction is wired in `drawScreenImage` right after the
`ImGui::Image` (the drag/wheel reference that item), mutating `voxelCam_`;
orbit elevation is clamped to ±1.5 rad off the lookAt poles.

**Phase 3 panel** (`renderVoxelSettingsWindow`, View ▸ "3D voxel
settings…") — live controls for `voxelDepth` / `colorShift` / `cubeFill` /
`superSample` / `ambient` + `mono` / `perColorDepth` checkboxes, plus Reset
view / Reset settings. The renderer is owned up-front at settings-load (its
ctor is GL-free) so the panel and the `voxel_*` persistence keys bind straight
to `voxel3d_`, even before the view is first enabled; grid resolution stays
auto (display-driven, not a knob). Next (P5, **deferred**): a rewind tie-in
"freeze + orbit a rewound frame" — note this already works for free (the view
samples the live framebuffer, which the rewind restore updates), so it's
documentation + polish rather than new plumbing.

## IWM (//c+ on-board)

**Release diagnostics.** `iwm_underrun_diagnostic` checks that the 5.25-inch
shadow FSM and probes with no Sony selected emit no underrun warning. A
3.5-inch write underrun is reported once per process, including across guest
retries; the WHD write gate still clears on every occurrence. Host logging
does not change the guest state machine or snapshots.

`IWMDevice.{h,cpp}` — a port of MAME `machine/iwm.{h,cpp}`, identical to
[D] `mame0287` for the bit windows, `read_register_update_delay`, `mode_w`,
`data_w` and the read/write state machines, side-effect order included. It
is **not** verbatim, deliberately: the state machine runs on the controller's
own 7.16 MHz FCLK (`POM2_IWM_TICKS_PER_CPU_CYCLE`), Q3 is not modelled — on
a motor-off during a synchronous write MAME's timeout counts Q3 ticks (~4.1 s)
where the FCLK timing gives 1.17 s, and POM2 follows the FCLK; a drive with
no flux returns amplifier noise (`noiseTransition`) where MAME shifts zeros;
the catch-up is bounded (`kMaxSyncCatchUpTicks`). Each is justified in the
code. Audit and per-citation verdicts:
`docs/audits/parite-iwm-2026-11-01.md`. Full state
machine (`MODE_IDLE/ACTIVE/DELAY` for `m_active`; `MODE_READ/WRITE`
for `m_rw`; `S_IDLE/SR_WINDOW_EDGE_0/SR_WINDOW_EDGE_1` for read bit
walker; `SW_WINDOW_LOAD/MIDDLE/END/UNDERRUN` for write). Drives flux
via `DiskImage::getNextTransition` (5.25") or
`Sony35Drive::nextTransition` (3.5").

**Live wiring**:

1. `EmulationController` constructs the IWM, hands it to
   `Memory::setIWM`. Reset paths (`hardReset`, `coldBoot`,
   `bootFromSlot`) call `iwm.reset()`.
2. Memory routes `$C0E0-$C0EF` on //c+ (`IIcClassProfile::isPlus_`)
   through IWM (MAME
   `apple2e.cpp:2798-2801` gating on `m_isiicplus && slot == 6`).
   Plain //c uses `A2BUS_DISKIING` at sl6. On //c+ slot-6 DiskIICard
   still observes the access (motor sound / turbo / head tracking).
   **Selective authority (2026-07-29)**: even with
   `iwmAuthoritative=true` (default) the IWM's byte is returned ONLY
   while the SmartPortHub routes to a 3.5" Sony
   (`hub->active35Selected()`); 5.25" data always comes from the
   DiskIICard LSS, and the IWM's `flushWrite` pushes no 5.25" flux
   (history: CHANGELOG 2026-07-29). Ownership rule: one controller per
   drive class per direction. Three MAME-parity sense rules ride along:
   status SENSE reads HIGH with no selected drive (`iwm.cpp:129`;
   otherwise the //c+ boot drive-scan spins at `$F0FC`),
   Sony DSKCHG latch polarity (`floppy.cpp:560/672/723`, mac wpt_r
   `!m_dskchg` — empty drive must sense "changed/empty" HIGH), and
   DIR init 0 (`floppy.cpp:290`). Diagnostics: `POM2_TRACE_IWM_SENSE=1`
   logs `[SENSE]/[STROBE]/[IWMST]/[IWMMODE]` transitions;
   `build/tests/iicplus_boot_probe` boots the full //c+ stack headless
   (`POM2_PROBE_SHADOW=1`, `POM2_PROBE_KEYS='SAVE T~'`). Pinned:
   `iic_plus_boot_write`.
3. DiskIICard pushes `setFloppy(image, qt)` to IWM from `insertDisk`/
   `ejectDisk`/`selectDrive`/`seekPhaseW`. IWM's `nextTransition`
   queries `DiskImage::getNextTransition(qt, from*2/7)` and scales the
   answer back by 7/2 (flux events in LSS-cycle space; IWM in ticks,
   `POM2_IWM_TICKS_PER_CPU_CYCLE` = 7 per CPU cycle).
4. `EmulationController::tickFrame()` (and the threaded worker loop)
   calls `IWMDevice::tick(mem.getCycleCounter())` once per video frame
   so the 1-emulated-second drive-disable timer drains when //c+ alt
   firmware stops poking `$C0Ex`.

`iwmAuthoritative` toggle (`Memory::setIWMAuthoritative` or
`POM2_IWM_AUTHORITATIVE=0`) drops data path back to DiskIICard's LSS
for A/B compare. IWM state advances either way. Exercised by the
`test_iicplus_boot_trace` probe (`cmake --build build --target probes`;
not a ctest).

**Window-size scaling**: MAME's `iwm.cpp:290-301 half_window_size` /
`:302-313 window_size` are IWM-clock ticks (//c+ runs IWM off
A2BUS_7M ≈ 7.16 MHz). POM2 ticks the IWM in `POM2_IWM_TICKS_PER_CPU_CYCLE` (7) units
per CPU cycle, so MAME's constants are verbatim (see § SmartPort 3.5"
stack, fault 1).

**MAME parity audit fixes** (2026-05-16): `data_w` handshake gate
(MAME `:311-318` — clear WHD bit 7 only when mode bit 0 set);
`mon_w` propagation (`:194-195/234/91` — drop old / raise new on
motor); `devsel_cb` extra moments (`:79/236/92` — `device_reset`,
MODE_DELAY entry in non-timer mode, `update_timer_tick` exit);
`set_write_splice` call site wired (`:218-221`, body still stub —
`DiskImage::setWriteSplice` TODO); `read_register_update_delay`
(`:363-366`, returned 1/1 instead of 1/2). Pinned:
`iwm_device_smoke`.

**A snapshot may not hand the walker an impossible gap** *(2026-09-07,
found by `fuzz_snapshot`)*. `sync()`'s bit-cell walker closes the interval
between `lastSync_` and `now_ × 7` **14 ticks at a time**, so a blob whose
two timestamps come from different timelines would loop ~10¹¹ times on the
CPU worker inside `loadSnapshotState`, with `stateMutex` held. It is
reachable from a `.pom2snap` three ways: `Memory`'s //c+ IWM section,
`LironCard`'s blob and `IIcExternalSmartPort`'s.

Two independent guards, because either alone is a single point of failure:

- **The blob is rejected** (`IWMDevice::loadSnapshotState`) when a mode word is not an enum value, when a
  tick count would overflow the `× POM2_IWM_TICKS_PER_CPU_CYCLE` conversion,
  or when the gap exceeds `kRevolutionTicks` (`:93`) *while a walking mode is
  active*. A rejected section fails the load; it does not silently zero.
- **The walker is bounded** at `kMaxSyncCatchUpTicks = 4 × kRevolutionTicks`
  (`:110`, applied in `sync()`) with a one-shot warning, so the *honest* path
  that reaches a large gap — an idle drive re-enabled after minutes — cannot
  hang either. Four revolutions is more history than any read needs and
  bounded work.

**Not yet ported**: Q3 fast clock (1.86 MHz, Mac/IIgs only); full
`DiskImage::setWriteSplice` body (WOZ re-master parity).

## SmartPort 3.5" stack

`Disk35Image` + `Sony35Drive` + `SmartPortHub` — full Sony GCR
read+write for //c+.

*Image+drive*. `Disk35Image` loads 800 K `.po`/`.2mg` **and `.woz`**.
`Sony35Drive`
responds to IWM phase-as-command bus (MAME
`mac_floppy.cpp::seek_phase_w` + Apple //gs HW ref) and to
MIG-driven `m_35sel/m_intdrive/m_hdsel` (MAME `apple2e.cpp:638-679
recalc_active_device`). `senseR()` returns active-low register file
(`/INSERTED`, `/TRACK0`, `/READY`, `/MOTOR ON`, `/SWITCHED`, …).

*The read path through the IWM works, and here is the test that says so*
(2026-09-01). `tests/sony35_iwm_read_path_test.cpp` drives the whole chain —
`Disk35Image` blocks → the zoned GCR encoder → flux → `IWMDevice`'s bit-cell
window walker → `$C0EC` polls → `sony35::decodeSectors` → blocks — with no
firmware anywhere in it, over all five speed zones on both heads. Set
`POM2_DUMP_GCR=1` for the per-mode and per-track tables;
`POM2_GCR_CONTROL_ONLY=1` runs only the encoder→decoder control, which is what
to reach for if it ever fails: it says in one run whether the format or the
controller broke.

It found two faults, which are now rules:

1. **The IWM is clocked in IWM ticks, not CPU cycles.** It is wired to
   A2BUS_7M on a //c — 7.159 MHz, exactly 7× the 6502 — and a Sony cell is
   2.02 CPU cycles, too coarse to place a window edge in. The state machine
   and `Sony35Drive`'s flux timeline count in
   `POM2_IWM_TICKS_PER_CPU_CYCLE` units (CpuClock.h), so MAME's window
   constants are verbatim.
2. **The flux query asks from `lastSync_`**, as MAME does, not
   `lastSync_ + 1`: `nextFluxChange` is a local reset on every `sync()`
   entry, so a transition one tick past the last sync point would be
   dropped for good (about once every 35 bytes — fatal for a 700-byte data
   field).

Only IWM mode $0A reads a Sony disk, and that is correct rather than a
limitation: it selects the 14-tick window and the cell is 14.17 ticks. $02 and
$12 (28 and 36 ticks) are the 4 µs 5.25" settings.

Consequences: snapshot blobs are **`IWM2`** (the FSM stamps are ticks — a
different number for the same instant; the loader still takes `IWM1` and
scales), and `Sony35Drive::writeFlux`/`nextTransition` take ticks, because
read and write must share one timeline or a write lands on a different cell
than the read that verifies it.

**And the //c+ firmware drives all of it** — pinned separately by
`iicplus_boot35`, which cold-boots the real ROM with an 800K image in the
internal bay and asserts ProDOS reaches the text page, the motor ran and the
head left track 0. One trap in writing such a harness: plug a `DiskIICard`
into slot 6 even with no 5.25" media. `IIcClassProfile::ioReadIWM` falls
through to that card whenever a 3.5" drive is not selected, and an
unclaimed slot answers with open bus — `$FF` on a bare `SlotBus` with no
floating-bus source (see [§ Slot bus](#slot-bus--irq-aggregation)), and
often enough `$FF` on a real floating bus — and **bit 5 of `$FF` reads as
"drive enabled"**, sending the firmware down a branch the real machine
never takes.

Three traps the harness hit, all of which produce a false conclusion about the
hardware if you miss them: stepping the head while side 1 is selected silently
addresses registers 8-F (`regSelect()` is `{ HDSEL, CA2, CA1, CA0 }`, so
"step" becomes "MFM mode on" and the head never moves); the mode register is
written by an odd-offset write with **both** Q6 and Q7 set, so a sweep that
gets that wrong measures mode $00 every time; and the IWM's `sync()` walker
only moves forward, so handing it a timestamp older than one it already
reached returns an empty stream for the rest of the run.

*`LironCard` — the same hardware as `SmartPortCard`, at the other level*
(2026-09-01, catalog `liron`). `SmartPortCard` answers ProDOS's block calls
from the host and borrows only the Liron dump's identity bytes; it works and
is the quick choice. `LironCard` is the card as silicon: the real 4 KB EPROM
executing, an `IWMDevice` behind `$C0nX`, and — this is the part that took a
day to find — an intelligent drive on the other end of the port, because that
is what the firmware talks to. Wiring differs from the //c+ in exactly one
place — a Liron has no MIG, so the IWM's SEL line is head select (and bit 3
of the Sony register address), where `SmartPortHub` uses the MIG's
`$CE40/$CE60` (MIG offsets `$240/$260`).

It boots, over the SmartPort **bus**. The scan at `$C800` drives PH1 + LSTRB
high, asserts SEL and the motor, polls the status register 50× for SENSE, and
reports ProDOS `$28` on timeout; that handshake is answered only by an
intelligent device (UniDisk 3.5, own 65C02), and the scan has no dumb-drive
fallback. `SmartPortBusDevice` is that device, at the byte level — see the
next section. Pinned by `liron_boot35` (ProDOS 8 on the text page, blocks
read over the bus) and `smartport_bus_handshake` (the exchange itself). The
Sony mechanisms under the IWM are bypassed while the responder is live
(`busLive()`: enabled and a bay holds media); with it off, or nothing
mounted, the card is a Liron with an empty port and the firmware says so.

**A full chain: fourteen units, 3.5" or hard disk** *(2026-09-11)*. The card
had two fixed 3.5" bays. It carries 2 to 14 units now (`LironCard::setUnitCount`,
same pair rule as `SmartPortCard::setUnitCount`), fourteen out of the box,
and a unit holds either kind of disk: a 3.5" 800K image (`Disk35Image`) or a
ProDOS hard disk up to 32 MiB (`Block512Backing`). To this firmware both are
block devices on the bus — the //c, running the same code byte for byte,
already served HDV units through the same responder — so `ImageUnit` answers
for whichever is loaded. There is no type selector: the FILE decides — a
`.woz`, or anything that loads as an 800K 3.5", is a 3.5"; anything else (and
anything past 1 MiB, unread) is a hard disk. `mountBay` loads the incoming
disk first and only then retires the other kind, so a file that fails to
mount leaves the unit's disk in place. Hard disks get what every block card
has: the two-phase mount (`adoptBay`, which declines a 3.5"-sized image so it
goes to `Disk35Image`), the two-phase eject (`prepareEjectBay`), and the
background autosave (`blockBackings()`, index = bay); 3.5" bays keep their
one-phase mount and two-phase whole-file flush. Only bays 0-1 have a Sony
mechanism behind the IWM (`kDrives`), for the dumb-drive path the responder
replaces.

Why fourteen, measured with `roms/apple2e.rom`, the real EPROM and ProDOS 8
2.4 (`liron_chain`): the firmware's INIT scan numbers sixteen units without
complaint; ProDOS lists them all up to twelve (S5, S2, S4, S1, S6, S7, two
drives each, when those slots hold no disk device) and stops at thirteen
with fourteen on the chain — its device table has fourteen entries and
S3,D2 stays /RAM's. So `kMaxUnits` is 14 (and `SmartPortBusDevice::kMaxUnits`
with it); a machine without /RAM can list all fourteen. A count saved in
`media_slotN_bays` wins over the default; 2 is the setting for a ProDOS older
than 2.4, which does not remap units 3+. `bayCount()` IS the unit count, so
every generic walk (restore, flush, eject-all, the status-bar chips, the
media panel) sees the chain the guest sees; `mountBay` refuses a bay past it,
and `StorageCoordinator::setMediaBayCount` refuses to shrink over a loaded
bay. The count is configuration, not state; the snapshot carries the full
media mask as its last tail (the older byte held bays 0-7 only).

Host routing (`StorageCoordinator::lironSlot`): with no HDV, CFFA or SmartPort
card, a Liron is the boot target for hard disks and 3.5" disks alike — the
Disk Library's HDV mount and mount-and-boot (unit 0), its 3.5" route
(`mountDisk35OnLiron`), drag-and-drop and the CLI positional
(`ensureHdvBootTarget` no longer auto-plugs a second card beside it). The
notch reaches every unit through `MountableMediaCard::setBayHostWriteProtected`.
UI: *Internal Disks & Media*, the `units` combo beside the card's name; the
guest sees a new count at its next boot. Pinned by `liron_chain` (a 14-unit
chain of seven hard disks and seven 3.5" disks booted off a hard disk, 12,
8, 2), `hdv_free_bay` (the library's routes) and `storage_coordinator`.

Two card-side bugs the real firmware exposed, both worth knowing when wiring
any IWM card: the phase lines must reach EVERY drive on the chain, not only
the selected one (the firmware sets the register address up before enabling a
drive); and `devsel` must not pick the drive on a Liron, because SEL is head
select there.

**/READY does not wait for the spindle** *(2026-09-08, bug hunt #9)*. A
medium in the bay is READY: the //c+ firmware's probe strobes MotorOff
(write register 6) and then polls `Sony35Drive` sense register `$E` before
it re-enables the drive, and only a writable medium reaches that probe (the
ROM's `$E974` gate reads register `$9` first, and a write-protected medium
skips the whole transfer). Deliberate divergence from MAME, whose `m_ready`
follows `mon_w` and whose register `$9` polarity is the inverse of the //c+
ROM's (confirmed against the ROM at `$E997`: 0 = write protected). Pinned
by `iicplus_boot35`, which boots both a write-protected and a writable copy.

**A clean image is not evidence of a dead write path** *(2026-09-12)*.
ProDOS 8's boot-time write here is idempotent, so `decodeAndCommit`'s
"only write a block that differs" guard correctly commits nothing.
`Sony35Drive::sectorsDecoded()` / `sectorsCommitted()` are the observable
that distinguishes them: the first counts sectors the decoder ACCEPTED out of
the cells the head wrote, the second the subset that changed a block. The
test asserts the first on a writable medium and asserts it stays **zero** on
a write-protected one — `writeFlux` early-returns on `isWriteProtected()`,
which is what makes the assertion mean something in both directions.

### The SmartPort bus (SmartPortBusDevice)

The exchange between a Liron-class controller and a UniDisk 3.5 is a byte
stream through the IWM's data register, so POM2 answers it at the byte level
rather than emulating the drive's processor — the same seam `SmartPortCard`
uses one layer up (docs/lle_vs_hle.md). Everything below was read out of
`roms/liron.rom` with POM2's own `disassemble6502`; the //c's bank 1 is the
same code, so the addresses serve both machines.

| Address | Step |
| ------- | ---- |
| `$C800` | send: PH1 + LSTRB up, mode `$07`, SEL, motor; poll status 50× for SENSE HIGH (timeout → `$28`); REQ (PH0) up; sync `3F CF F3 FC FF C3`; seven header bytes; odd section; groups; two checksum bytes; `$C8`. Then wait for SENSE LOW within ten polls (`$C943`, else `$01`) and drop REQ (`$C949`). |
| `$C960` | receive: PH1 + LSTRB up; wait SENSE HIGH; REQ up; hunt `$C3` in thirty reads; header into `$0051`..`$004B` (dest, src, type, aux, **status**, odd count, group count — each `AND #$7F`); odd bytes; groups via the slot page's reader at `$Cn21`; checksum; `$C8`; wait SENSE LOW (`$C5E8`); drop REQ (`$C5ED`). |
| `$CE00` | INIT scan: one INIT per device, dest `$81`, `$82`…; reply status zero = "more devices follow", non-zero ends the scan; the count lands in `$07F8,n` and every later unit number is checked against it (`$CCD1`). |
| `$CBE6` | calls: command contents = `$42..$4A` — command, **parameter count** (the table at `$CDE3`), buffer, 24-bit block; the **unit is the packet's destination** (`$CD02` swaps the chain number into `$5A`, `$C837` puts it on the wire). WRITE is followed by a `$82` data packet of 512. The reply's status byte is the ProDOS result — `$00` for a good READ, and for STATUS the four status bytes land at `$45` (bit 4 of the first must be set or the firmware returns `$2F`). |

Frame: `FF… $C3 | 7 header | odd section | groups | chk1 chk2 | $C8`, every
byte carrying bit 7. Contents travel as an odd section (marker + up to six
bytes) and seven-byte groups behind their own marker, most significant first
— the ROM's tables at `$CA27/$CA37/$CA47/$CA57` are just `$80`/`$00` masks
keyed on the marker's bits. Checksum = XOR of the header WIRE bytes and the
decoded contents, sent 4-and-4, recovered as `((chk2 << 1) | 1) & chk1`.
`SmartPortBusDevice` decides packet completion from the header's counts, not
by hunting `$C8` (a data byte `$48` is `$C8` on the wire).

**The ACK line is a handshake, not a presence flag.** SENSE is HIGH
whenever REQ is low (device ready); it goes LOW when a packet has been taken
or a reply fully read, the host waits for that edge before it releases REQ,
and the release is what makes the device ready again — and what puts a
prepared reply on the wire. Modelled as "high while no command is pending",
the second probe of every session finds no device.

Three more protocol rules: the write handshake's bit 6 is an
underrun flag the firmware waits to see **clear** (answer `$80`, not `$C0`, or
it parks in the drain loop at `$C92C`); the byte the sender stores after the
terminator (`$C933`) is not part of the packet and must not kill the reply
just armed for it; and the enumeration's reply buffer is a few bytes of ZERO
PAGE, so answering an INIT with 512 bytes walks over `$004B/$004C`, the very
fields that say how long the packet is, which reads like a checksum failure.
`POM2_TRACE_SMARTPORT_BUS=1` prints every byte in both directions;
`IWMDevice::setBusCapture` keeps the bytes out of the IWM's shifter so the
traffic raises no "write underrun".

**What the responder answers, by call** *(2026-10-24, from the Apple IIc
Technical Reference's UniDisk 3.5 notes)*: STATUS codes $00 and $03, and $05
on a UniDisk (eight zero bytes); every other code — $01 DCB, $02 newline —
is $21. CONTROL code $00 (reset) and $04 (eject) succeed; $01-$03 and
$05-$07 (set DCB, newline, interrupt, and the UniDisk's own 65C02
EXECUTE / download, not modelled) are $21. READ $08 and WRITE $09, the
524-byte Macintosh block calls, are $01 — the WRITE after its data packet,
which the firmware sends regardless.

Backing is a `SmartPortBusUnit` (media / block count / write-protect /
read / write / UniDisk-or-HD DIB kind) — `LironCard` adapts its
`Disk35Image`s and `Block512Backing`s, `SmartPortCard` its `SmartPortUnit`s.
The DIB kind is independent of media: an ejected HDV stays type `$02`
subtype `$20`, an empty UniDisk stays `$01`/`$00`. The chain length is the
owner's (`setUnitCount`: 14 on a `LironCard`, 8 by default on a
`SmartPortCard`); INIT answers "last device" on the last unit.

**An oversized odd count is refused** *(2026-09-08, bug hunt #9)*. The odd
section is the remainder of a 7-byte grouping (0..6) and its high-bits
marker carries six bits; a header claiming up to 127 shifted the marker by
that many places — undefined behaviour on the `int` promotion, reachable
from any guest that writes its own header byte to `$C0nD`. `decodeContents`
refuses such a frame (not parsed, not answered, the sender's retry loop
recovers). Pinned in `smartport_bus_device`; found by a 3000 × 3000 bus fuzz
under ASan + UBSan that is otherwise clean.

### The //c external 3.5" port (IIcExternalSmartPort)

**Eight units on the chain** *(2026-09-08)*, fourteen since 2026-09-11
(`SmartPortBusDevice::kMaxUnits`), so the slot-5 card's `unitCount()`
reaches the //c's firmware whole: with six units (two 3.5", four HDV) the
32 KB //c ROM's INIT scan numbers all six and ProDOS 8 2.4.3, booted from
the internal 5.25", lists S5, S2 and S4 D1/D2 next to S6 and /RAM; at
eight, the card's default, S1 D1/D2 join them — eleven ProDOS devices in
all. Pinned by `iic_smartport_six_units` (eight, six, and two at 2).
The bus blob states its own table length (bug hunt #12, CHANGELOG
2026-09-09): magic `SPB2` carries `kMaxUnits` before the ids, `SPB1` is
read as exactly four, and a table longer than this build's `kMaxUnits`
renumbers at the next INIT rather than answering for half a chain. Both
owners (`LironCard`, `IIcExternalSmartPort`) hand the section the whole
remainder of *their* blob, so it must never read past its own table.
Pinned by `smartport_bus_blob_compat`.

On a //c one IWM drives the internal 5.25" and the rear connector; the enable
line picks the drive. POM2 keeps the 5.25" on `DiskIICard` (its LSS is the
write authority everywhere, and a second controller on those soft switches
once sent DOS 3.3 into seek storms — `iic_diskii_no_iwm_conflict` pins that
the machine's shared IWM stays out of it). So the external port carries its
**own** `IWMDevice`, used as nothing more than a register tracker — Q6/Q7,
enable, SEL, the phases — with no mechanism attached, and a
`SmartPortBusDevice` that answers the bytes. `IIcClassProfile::ioReadIWM /
ioWriteIWM` route `$C0E0-$C0EF` to it on the plain 32 KB //c; it tracks every
access and **claims** one only while the firmware is addressing the bus
(PH1 + LSTRB high with the port enabled) or a transaction is in flight, and
only while a unit holds media (`live()`). Everything else falls through to
the Disk II exactly as before — and a claimed access is not forwarded to the
Disk II as a side effect either: on the real machine the internal drive is
not enabled during that traffic, and forwarding it left the card's empty
second bay spinning for ever after a 3.5" session.

The units come from whatever sits in slot 5 through
`SlotPeripheral::smartPortBusUnit` — the built-in `smartport35` the //c
profiles plug there — so the media panel is unchanged: what the user mounts
on "slot 5" is what the firmware finds on the port. `SmartPortBusPort.h` is
the MACHINE↔DEVICES contract; `EmulationController` owns the port and hands
it to `Memory`, which forwards it to each //c-class profile it builds. The
port travels in snapshots as a self-identifying tail of the //c-class
profile's blob (`XSP2`: its private IWM behind a length, the bus state,
the phase byte and a four-byte media mask; `XSP1`, with a one-byte mask,
still loads), and `LironCard` carries the same for its own IWM and
bus (`LIR2` since 2026-10-17; `LIR1` still loads). The rewind ring snapshots every frame and a block transfer
spans several, so "start clean on restore" had meant a rewind landing
inside one handed the firmware an empty reply; a blob without the tail
still restores and starts the port clean.

**The //c+** has the same connector and its own SmartPort implementation
(bank 1, trampolined through page 3; the bus send at `$C895` with the Liron's
sync table, the presence scan at `$F223` — fifty SENSE polls with SEL on
drive 2). There the shared IWM already owns the port for the MIG-routed Sony
drives, so the port does not track registers of its own: `ioReadIWM /
ioWriteIWM` perform the access on that IWM and call the contract's `shared*`
hooks around it (`sharedWantsWrite` → `setBusCapture`, `sharedAfterWrite`,
`sharedAfterRead`), same claim rule, same answers. One protocol fact only the
//c+ exposed: **chain numbers are the host's**. Each INIT names the next
device with whatever number the scan reached — 1 on a Liron or a //c, 2 on a
//c+ whose internal drive is device 1 — and a responder that assumed 1 refused
every //c+ READ with `$2F`. `SmartPortBusDevice` now assigns on INIT and
forgets on bus reset. Pinned in `iic_external_smartport` (D: empty bay boots
the external 3.5"; E: internal boot lists both units).

**Three rules bug hunt 3 added** (2026-09-01). A `$C0Ex` write the port
claims is dropped from the slot bus (`ioWriteIWM` returns the claim; the
read side already did this) — the packet bytes are the exact shape of a Disk
II write sequence and the card spliced them as flux. On a //c+ whose
firmware serves the port, `EmulationController::bootFromSlot(5)` is a reset
(`Memory::iicPlusBootsSlot5ByReset`): the real `$C500` entered directly never
scans the port, the reset-time scan at `$F223` does. And a frame whose
checksum fails gets no reply, while any change in which units hold media
resets the protocol (`live()` compares a media mask) — a stale half-frame
must never be spliced with the next transaction.

**Media persistence for cards without a keyspace** (`LironCard` today):
`genericMediaCard` (`StorageCoordinator.cpp`, file-local) picks any `MountableMediaCard` that is
not a SmartPort, CFFA or HDV card — those keep their own keys, which are on
disk in every user's settings — and persists its bays under
`media_slotN_bayK_path` / `_writeback`, restored with the same cwd anchors
as the SmartPort units. A card whose chain length is a user choice
(`MountableMediaCard::bayCountChoices`, the Liron's 2/4/…/14) adds
`media_slotN_bays`, applied before its bays are restored.

**The 16 KB //c (ROM 255)** has no SmartPort firmware: its `$C500` is not a
disk page (`FF 20 4D CE …`), so nothing on that machine can speak to an
intelligent drive — historically the reason for the ROM 0 upgrade. Its rear
connector takes a second 5.25", which is `DiskIICard` drive 2; a 3.5" there
is reachable only through the host-served `$C500` substitute.

*WOZ/MOOF GCR images*. `Disk35Image` retains both the captured track
representation and a decoded block projection. `loadWoz` reads WOZ2/MOOF
chunks; `Sony35Gcr` decodes GCR sectors. Native IWM writes use
`Sony35Drive::writeFlux` and `Disk35Image::writeFlux125ns` to splice captured
transitions, preserving 125 ns timing and unrelated tracks/metadata.
`Disk35Image_Bitstream.cpp` serializes the edited capture. This is separate
from raw-image writes, where `Sony35Drive::decodeAndCommit` updates blocks
from the written track and checks the latched track/head (`sony35_write_head`).
GCR block services continue to refuse writes: export the decoded contents to
a raw `.po` for that workflow. MFM MOOF sector splicing is a separate
SuperDrive-only block path; it does not imply native Sony MFM support.

Three things that decide whether it works:

* The track is a **circle**. Walking it once loses the sector straddling
  the seam — ~1 per track-side, ~150 blocks on an 800K disk. The loader
  walks one revolution plus an overlap and de-duplicates by block.
* GCR WOZ/MOOF **block writes** are refused. Native IWM flux writes are
  supported when file/container protection and write-back policy allow them;
  `setWriteBackEnabled` never overrides physical protection.
* `classifyDiskForSlot` reads `INFO.disk_type` rather than sniffing size
  (flux size describes the dump, not the payload), so an 800K 3.5" WOZ
  reaches the Sony bay instead of the Disk II. A 5.25" WOZ mounted in the
  3.5" bay is refused by name, and vice versa.

Pinned by `woz35_load`: a synthetic WOZ2 built with an INDEPENDENT
encoder (written from MAME `build_mac_track_gcr`, not POM2's tables — a
test sharing them could not catch a bad table), round-tripped byte-exact
across a zone boundary on both heads.

*IWM wiring*. `IWMDevice` exposes `phasesCb_/devselCb_/sel35Cb_`
(MAME `iwm_device::phases_cb/devsel_cb/sel35_cb`); wired via
`SmartPortHub::attach`. `nextTransition()` dispatches between
`DiskImage*` and `Sony35Drive*` via `setFloppy/setSony35`. `$C0EE`
WPT bit consults `Sony35Drive::senseR()`.

*No-disk noise flux*. With no media `nextTransition()` would return
`INT64_MAX` → read FSM shifts only 0-bits, `data_` stays `$00`, bit-7
never asserts → boot's wait-for-byte loop spins forever. Falls back
to `noiseTransition()` — deterministic LCG keyed on read-window
index, straddles `windowSize()` boundaries so SR accumulates 1s/0s
and emits garbage bytes with bit-7 set. Lets //c reach **"Check Disk
Drive."** and //c+ reach **"UNABLE TO FIND A BOOTABLE DISK ONLINE."**
at power-on. Pinned: `iic_nodisk_boot_trace_smoke`.

*GCR encoder* (verbatim MAME `flopimg.cpp::build_mac_track_gcr
2017-2106`). Five speed zones (`kCellsPerRev[zone] = 30318342 / RPM` for RPM
{394, 429, 472, 525, 590} = {76950, 70672, 64233, 57749, 51387}, MAME
`:2019-2027` and its `60.0 / 1.979e-6` at `:2094`), per-zone CPU-cycles-per-rev
= `60 × clock / RPM` — the clock being the video standard's crystal clock
(`Sony35Drive::setStandardClock`, since 2026-09-16; it was the NTSC
constant on PAL too, 0.7 % long), never the accelerated one: the IWM counts
ticks of the same crystal, so an accelerator must not stretch the
revolution (`device_standard_clock`), 64-entry `kGcr6fw[]` (MAME line
967), `gcr6Encode(va,vb,vc)` 3-in-4-out packer (MAME line 512).
Per-sector: 8× self-sync (384 cells) + D5AA96 addr prologue + 5 GCR
header + DEAAFF addr epilogue + 2× self-sync + D5AAAD data prologue +
174× 3-in-4-out + 4-byte checksum + DEAAFFFF epilogue = 6208 cells.
Block-to-physical 2:1 interleave (`si = (si+2) % ns; if(si==0) si++`).

*Flux write-back*. `Sony35Drive::writeFlux` splices flux into cached
cell buffer, runs GCR→blocks decoder (MAME `flopimg.cpp:2107
extract_sectors_from_track_mac_gcr6`). Recovered sectors that differ
push via `writeBlock`; image reaches its file through the floppy
autosave (`takeWriteBack`, ~1 s after the drive goes quiet) and on eject
or shutdown. WP honoured. Nibbliser port of `flopimg.cpp:
1530 generate_nibbles_from_bitstream`. **Gotcha**: cycle↔cell
rounding uses round-to-nearest on decode side; encoder uses floor on
`cycleForCell = i × period / n`. Without symmetric rounding,
integer-truncated `2.024 → 2` pushed every transition one cell early
and lost the first sector's addr marker.

*UI / CLI / persistence*. `Disk35Controller_ImGui` (3 Sony slots:
internal = on-board //c+; external 1 and 2 = the daisy-chain).
Mount/Eject, last-error, scanner picks up `.po`/`.2mg`/`.woz` of the right size
under `disks_3.5/`. Toggle
`show_disk35_panel`. CLI: `--35-disk1/--35-disk2/--35-disk3`; settings:
`disk35_path_1/_2/_3` (+ `disk35_connected_2/_3` for the external drives).

Pinned: `smartport_35_smoke` — load + size guard, SENSE
empty/in-slot, motor strobe, hub recalc (devsel=1+35sel=true AND
devsel=2+intdrive=true), phase fwd, marker placement (12+12 on track
0), full encode→flux→splice→decode→block-readback round trip, WP
short-circuit.

### Sony and intelligent UniDisk identification (2026-09-27)

Apple 3.5 (Sony) is an IWM mechanism; UniDisk 3.5 is an intelligent
SmartPort device. Floppy Emu implements either depending on its selected
mode, and its SmartPort HD mode is intelligent too. The UI and mount routes
keep these identities distinct. Liron accepts intelligent UniDisk / HD,
not Apple 3.5 or a physical Apple 5.25 drive. See the
[BMOW manual](https://www.bigmessowires.com/femu-instructions.pdf).

External Sony mechanisms start disconnected; mounting attaches them, while
ejecting only removes their media. Connection settings persist separately
and may be changed in the Sony panel once affected disks are ejected. This
prevents a ghost empty Sony from preceding an intelligent UniDisk.

The //c+ has an internal Sony and can address two external Sony drives.
They occupy S5D1, S5D2 and S2D1 respectively. The real ROM selects the
external 3.5 path with STA $CE40, and the 5.25 path with STA $CE60; this
differs from MAME's mig_w levels. Sony motor commands are latched by LSTRB,
not IWM enable. Real-ROM ProDOS MLI OPEN/READ/CLOSE tests verify each
external Sony, while DOS 3.3 write/read verifies the 5.25 path. A third
Sony snapshot section is appended after the historical mouse section.
See [Apple TIL 03435](https://www.savagetaylor.com/TIL/TIL03435.pdf) for
physical chain ordering and supported combinations: Sony first, intelligent
UniDisk / HD next, 5.25 last. The three-external-floppy limit is distinct
from logical HD units supplied by an intelligent emulator.

SmartPortCard now supports fourteen logical units (default remains eight).
ProDOS has fourteen device-table entries total, shared with /RAM and other
controllers; the configured chain size is not a promise that all volumes
will be visible. Snapshot v4 carries fourteen records; v3 retains its eight
and v1/v2 their two when loaded.

## Peripherals

**A Disk II read after a SmartPort write** *(2026-09-16, reported by
a2filecmd)*. The firmware talks to the rear port as DRIVE 2 of the IWM and
leaves drive 2 selected when it is done, and ProDOS's Disk II driver turns
the motor on BEFORE it re-selects drive 1 (`$D05F`, then `$D065`). So
`DiskIICard::control` runs `lssStart()` on that motor-on whenever the
selected drive EXISTS, media or not, as MAME does (`wozfdc.cpp` case 0x9,
`if(floppy) lss_start();` — `floppy` is the drive device); gating it on
media leaves drive 1 on a stale sequencer state and ProDOS answers $28 NO
DEVICE CONNECTED. Pinned by `iic_diskii_after_smartport` — real //c
firmware, ProDOS 2.4.3 + BASIC.SYSTEM, drive 2 empty, the copied file
compared byte for byte, and a check that ProDOS lists slot 5 at all
(without it the copy fails with PATH NOT FOUND and proves nothing).

**A media change does not interrupt the bus** *(2026-09-16)*.
`SmartPortBusDevice::mediaChanged` refuses only a WRITE whose data packet
arrives after its unit changed medium (an error reply, never silence);
everything else is served against the units as they are, and a drive whose
disk left answers "offline" — aborting the transaction would hang the
firmware's receive loop (`$CA02: LDA $C08C,X / BPL`), which waits for a
bit-7 byte before it counts its timeout. `readDataRegister` gives the host
$FF — an idle bus — when no reply exists at all, so every deliberate
no-reply path (bad checksum, unexpected packet) ends in the firmware's own
timeout. The port stays live while a transaction is in flight even after the
last disk leaves. LironCard shares all of it. Pinned by
`iic_diskii_after_smartport` (a mount in the other bay mid-WRITE, an eject
of the bay being written) and `smartport_bus_device`.

### Super Serial Card (slot 2) + telnet bridge

**Four corrections from Apple's manual** *(2026-11-05)*. The manual was
fetched again (archive.org `a2_Super_Serial_Card_installation_and_operating_
Manual`, text layer) and read at pp. 45-46 and Table A-7 (p. 53); the audit of
2026-11-01 (`docs/audits/parite-a2ssc-2026-11-01.md`) had recorded two of
these as "latent" and left them.

| What | The manual [B] | POM2 before |
|---|---|---|
| `$C0n2` bit 0 | "Clear To Send (CTS) is true (−) when 0" — the pin, through the 74LS365 at 3B (Tables 4-5, A-7) | a constant of the saved `dsw2`; `dsw2=0x53` made it say "false" while the 6551 saw CTS true |
| the `$C800` latch | "set by an access to the `$Csxx` space, and … reset by access to the `$CFxx` space or by a reset" (p. 45) | released at `$CFFF` only, kept across Ctrl-Reset |
| control code 0 | "`$0` = 16 times external clock" — on this card the 1.8432 MHz crystal, so **115,200** | "unconstrained": paced nothing |
| the buffers | two **74LS365** (2B, 3B) | comments named a 74LS259 |

The latch needed a hook, because the bus owns the claim:
`SlotPeripheral::releasesC800At(offset)` (default: `$CFFF` only) and
`releasesC800OnReset()` (default: no). The SSC overrides both.

**The default now has a source, and four more cards have their own**
*(2026-11-06)*. [B] Apple II Reference Manual (1979) p. 85, Fig. 8
"Expansion ROM Enable Circuit": the latch Apple recommends has S = I/O SELECT
and R = `$CFFF` — **no RESET input** — and Fig. 9 lets a card decode less
than the full address. So both facts are per card, read off each schematic:

| Card | Lets go on | RESET clears | Source |
|---|---|---|---|
| (the convention) | `$CFFF` | no | Apple's Fig. 8 |
| Super Serial Card | `$CF00-$CFFF` | yes | its manual p. 45 |
| Grappler (1981) | `$CFF0-$CFFF` | no | its manual's schematic (74LS30 over A4-A10) |
| Grappler+ | `$CFF0-$CFFF` | no | its manual's schematic (U8 over A4-A10; /RST to U2A, U2C only) |
| Liron | `$CFFE-$CFFF` | yes | board schematic, reverse-engineered (BMOW `liron.sch`) — the RESET half is [F] on that one reading |
| CFFA 2.0 | `$CFEF`, `$CFFF` | no | its manual's CPLD source (A4 not wired; flip-flops with CLRN = PRN = VCC) |

[C] Every ROM agrees with its decode — the bytes the card cannot serve are
unused: filler on the Grappler+, a copyright string on the Grappler, `$FF`
at `$CFFE`/`$CFFF` on the Liron, a lone `$FF` at `$CFEF` on the CFFA between
a table and a routine that runs `$CFF0-$CFFE`. [D] MAME releases every card
at `$CFFF` only. [F] Not read: ThunderClock+, Slinky, Workstation Card,
Videoterm, UltraTerm — they keep the default. Pinned by `c800_release`.

What a *read* of `$CF00` returns on a real SSC is not stated; POM2 keeps
returning the ROM's byte ([D] MAME). [F] — and probably wrong: on the
schematic the ROM's chip select and the bus buffer are both gated by the
latch being clear, which leaves them on for some 40-50 ns of an access that
needs 120 (SY2316B tCO). Settled by: `LDA $Cs00` / `LDA $CF00` on a real card.

115,200 is [B] for the arithmetic and [C] for the use: ADTPro @ 3580637b53fa
programs `$10` for it (`src/client/prodos/serial/ssc.asm:130`,
`BPSCTRL: .byte $1F,$10`). The manual itself lists fifteen rates and calls the
external clock "not supported" — it is what the silicon does, not what Apple
documented.

**One departure is kept, and is now written down**: the receiver. The 6551
"single-buffers data transfers" (p. 46) and a byte arriving before the last
was read sets OVERRUN and is lost (glossary). POM2 queues 4 KB on the host
side and raises overrun only when that overflows — a TCP peer delivers a
screenful in one segment, and RTS/DTR, the wires a real card uses to hold a
sender off, are not modelled toward the peer. The header of
`SuperSerialCard.h` states it, with what would settle it.

Pinned by `ssc_acia_smoke`: `testDipSwitch2CarriesCts`,
`testC800LatchFollowsTheManual` (with a plain card beside the SSC, which must
keep the convention), `testControlRegBaud`.

**Apple's EPROM and the mode switches** *(2026-09-26)*. The card now runs
the real firmware, Apple 341-0065-A (`roms/ssc_341-0065-a.bin`, 2 KB, CRC
`b7539d4c` — MAME `a2ssc.cpp:88-91`, byte-identical to AppleWin's
`SSC.rom`; RetroBIOS serves it inside MAME's `a2ssc.zip`). The map is
MAME's: `$Cn00` is the dump's last page, `$C800-$CFFF` the whole 2 KB
(`read_cnxx` / `read_c800`, `a2ssc.cpp:352-376`). `SlotCardFactory::
loadSuperSerialFirmware` finds it; without it the card keeps the
hand-assembled page below. A **//c never gets it** — its two ports are this
card with no card around it (`setBuiltInPort`), driven by the system ROM.

The firmware reads the **SW1:5-6 mode switches** at `$C0n1` (DSW1 bits `$03`:
`$00` communications, `$01` SIC P8, `$02` printer, `$03` SIC P8A —
`a2ssc.cpp:118-122`). `SuperSerialCard::setMode` sets them and rewrites DSW2
with them, because printer mode re-purposes three of its switches
(`a2ssc.cpp:128-144`: SW2:2 becomes "delay after CR", SW2:3-4 the line
width): 8N1 in communications mode, 80 columns and no CR delay in printer
mode. The mode (Super Serial panel, "Mode"; `--printer-port N:mode=…`)
defaults to printer in slot 1 and communications elsewhere, and both banks
are saved whole as `ssc_dsw1_slotN` / `ssc_dsw2_slotN`; **printer mode is what arms
the printer tap by default**, in any slot, and changing the mode in the panel
sets the tap to match. The tap stays its own tick (`ssc_printer_tap_slotN`
still wins at restore).

One behaviour change comes with the real firmware: in communications mode
it waits for `status & $70 == $10` (`$CAF5`) — transmitter empty **and** DSR
and DCD active — before every byte. With no telnet peer on the `auto` cable
(and the modem lines not tied) `PR#2` therefore waits — the model of a cabled
device that is switched off. It is **not** what a card with nothing plugged in
does: [B] the SSC's 15 kΩ pull-ups (manual p. 48, schematic R6/R2/R5) hold
those lines active, so
`cable=none` prints into the void and returns, as the hand-assembled page did
for the wrong reason (it checked TDRE alone). Printer
mode is unaffected while the tap is on (`deviceAttached()`). Pinned by
`ssc_firmware` (map, size gate, switches, factory, and a //e running `PR#2`
through the EPROM in both modes) and `serial_panel_boundary`.

The cable at the far end (`setCable`, `ssc_cable_slotN`), the raw DIP banks,
and what a detection routine may read without side effects are in
[docs/printer-detection.md](docs/printer-detection.md) §§ 4-6.

**The keyboard bridge is a terminal, not a clipboard** *(2026-09-09, bug
hunt #14)*. The `setKeyboardSink` wiring in `MainWindow_SlotConfig.cpp`
and `pom2_headless.cpp` feeds telnet bytes to `Keyboard::pasteKeyStream` /
`Memory::pasteKeyStream`, never to `Memory::pasteText` (a clipboard policy
that drops control bytes): same FIFO, cap, 7-bit mask and ][/][+
case-fold, no control filter (Ctrl-C, `$08`, ESC, `$04`, Ctrl-X reach the
guest), and the CR/LF collapse state is a member cleared by `reset()`, so a
CR LF split across two `recv()` chunks collapses too.
`onTransportConnected` clears the 4 KB RX ring (a real 6551 has a one-byte
RDR; the TX ring is the guest's and stays), and the RDR is a latch — MAME's
`read_rdr` returns `m_rdr` unconditionally (`rdrLatch_`, zeroed by a
hardware reset only). Pinned by `ssc_keyboard_bridge` (five cases plus the
negative control that the clipboard paste keeps its filter). Recorded, not
changed: POM2 ships SW2-6 (interrupts) on where MAME's DIP default is off —
a shipped-default policy, documented at `irqSwitchOn_`; the receiver
accepts bytes with DTR de-asserted, which `testEchoRequiresDtr` pins
deliberately for the `IN#2` console; and the RDR read clears `IRQ_RDRF`
where MAME's `read_rdr` does not call `update_irq()` — since fixed: an RDR
read no longer releases the IRQ, only a status read does (MEMORY-004).

**BINARY is honoured once agreed** *(2026-09-08, bug hunt #6)*.
`telnetBinaryRx_` / `telnetBinaryTx_` record what was agreed per direction;
the RX path then skips `normalizeLineEndings` (RFC 854's NVT translation
would corrupt XMODEM / ADTPro) and the TX drain stops escaping (IAC IAC
still doubled, RFC 856). Pinned by `testTelnetBinaryHonoured` in
`ssc_acia_smoke`.

6551 ACIA at `$C0A8-$C0AB` (data/status/cmd/ctrl). Status bit 4 =
TDRE (set unless CTS is inactive and a byte is held in TDR), bit 3 = RDRF
(RX queue), bits 5/6 = DCD/DSR, active-low (set when the line is
inactive; `deviceAttached()` = telnet peer or armed printer tap). `$C0A8`
is the RDR latch: the last byte received, `$00` after a hardware reset.

Hand-assembled slot ROM (used when the EPROM is absent), `$C200-$C2FF`: autodetect bytes (`$Cn05=$38`,
`$Cn07=$18`, `$Cn0B=$01`, `$Cn0C=$31`); `$Cn00` jumps over them to a
dispatcher at `$Cn11`, which tells PR# from IN# by CSW and enters the PR#
bind (`$Cn28`) or the IN# bind (`$Cn50`). Both program cmd=`$0B` first.
PR#2 hooks CSWL/CSWH (`$36/$37`) → `$C2B0`; IN#2 hooks KSWL/KSWH
(`$38/$39`) → `$C2E0` (load + ORA #$80). Reset clears rings.

**Pascal 1.1 ID block** at `$Cn0D-$Cn10` (NOT `$CnFB-$CnFF` — TODO
note was wrong): offsets of PINIT/PREAD/PWRITE/PSTATUS routines
after the `$Cn0B=$01`/`$Cn0C=$31` signature. Layout + calling
convention per real SSC ROM (6502disassembly.com/a2-rom/SSC). Pinned:
`ssc_acia_smoke::testPascalIdBlock`.

TCP listener on `127.0.0.1:port` (default 6502); one client. 4 KB
rings; telnet IAC (WILL/WONT/DO/DONT + 2-byte + `$FF $FF` literal)
handled by `processTelnetRx` so stock `telnet` connects. Swallowing an
option request is not the same as answering it — a client whose DO/WILL got
no reply stays in **line mode**, which is what made typing feel wrong.
`processTelnetRx` now **replies** (2026-09-07). And the ACIA's **transmit
interrupt** was computed and then thrown away (`(void)txIrqEnable`), so a
driver using command `$05`/`$09` and sleeping on TX IRQ never woke;
`IRQ_TDRE` is raised now. `TCP_NODELAY` on. The socket side lives behind
`SuperSerialTransport` (`SuperSerialTcpTransport.cpp`, pinned by
`ssc_transport_seam` and `ssc_tcp_transport`), injected at plug time; the
listener starts only when `ssc_listening_slotN` is true (the legacy global
`ssc_listening` still seeds the primary card). LF→CR RX symmetric; raw-mode toggle (default
OFF). Port + state persisted. Pinned: `ssc_acia_smoke`.

**The DIP switches, and the framing they describe** *(2026-09-07)*, all
against MAME `bus/a2bus/a2ssc.cpp`:

- **SW2-6 (the interrupt switch) is its own port**, not a bit of the
  memory-mapped DSW2 — `irqSwitchOn_` (`SuperSerialCard.h`,
  `setIrqDipEnabled`). It had been read as DSW2 bit `$20`, which upstream
  assigns to **Data Bits** (SW2:2), so the two settings moved together.
- **DSW1 defaults to `$FC`** (`lastDip1`, `SuperSerialCard.h:566`; communications
  mode — printer mode sets bits 0-1, above) — the 19200 the card claims
  in the panel. The old `$A8` decoded as 2400, so the documented rate and the
  advertised rate disagreed.
- **Echo needs DTR.** `echoLoopback = echoMode_ && dtrAsserted_`
  (`SuperSerialCard.cpp:508`): upstream gates the echo path on `!m_dtr`, and
  POM2's own TDR path already honoured DTR, so echo mode was the one way to
  transmit on a card the guest had hung up.
- **7-bit receive and parity are modelled** — `receiveDataMask()`
  (`:645`) masks the RDR to `wordLength_`, `evaluateRxFraming()`
  (`:651`) computes the parity the PMC bits ask for (odd / even / mark /
  space) and raises `SR_PARITY_ERROR`. A 7-bit driver used to see the eighth
  bit of every byte.

**Declined**: BREAK and the RTS line-condition modes. Both are conditions of
a physical line — a TCP stream cannot carry a break or a modem-control
transition, and inventing one would be a POM2 protocol, not a 6551.

**BINARY turns back off** *(2026-09-08, bug hunt #8)*. `answerTelnetOption`
updates `telnetBinaryTx_` / `telnetBinaryRx_` *before* its "never answer a
refusal we already agree with" guard, so a `DONT` / `WONT BINARY` after the
option was enabled clears it; a refusal that actually changes state is
answered (`WONT` / `DONT`, RFC 1143 § 7) while a cold one stays silent.
Pinned in `ssc_acia_smoke`.


**Tied modem lines** *(2026-09-08)*. `setModemLinesTied(true)` models a
null-modem / USB-serial cable with DCD and DSR strapped: the status pins
read active whatever the peer does and a connect/disconnect raises no
DCD/DSR interrupt. It exists for A2 File Cmd's VDrive bench: the harness
`pom2_playtest --ssc PORT` (in pom2adventure) plugs the card raw and tied,
and without it the bench's "host gone" case killed ProDOS with
`RESTART SYSTEM - $01`. Pinned in `ssc_acia_smoke`.

**That diagnosis was wrong, and the cable was innocent** *(2026-11-01)*. The
VDrive driver programs command `$0B`, which sets IRD, and [B] the WDC
W65C51N datasheet p. 13 (same sentence in the Rockwell R6551 and R65C51)
says a DCD/DSR edge interrupts "unless bit 1 of the Command Register (IRD)
is set to a 1 to disable IRQB". No 6551 would have interrupted. POM2
interrupted because MAME tests `m_dtr` alone ([D] `mos6551.cpp:534-555`
@ `mame0287`) and the port copied it. The gate is now `rxIrqEnable_`
(DTR asserted **and** IRD clear) at both sites. Tied lines remain a real
cable property and keep their switch; they are no longer the fix for
`RESTART SYSTEM - $01`. The VDrive driver's own IRQ handler, added the same
day on the belief that "a 6551 raises IRQ when DCD or DSR changes, whatever
its registers say", is likewise unnecessary.
`docs/audits/parite-mos6551-2026-11-01.md`.

### ProDOS clock card (slot 4)

ThunderClock+ compatible. ProDOS copies its clock driver to RAM (~$D742)
and patches `$BF06-$BF08` to JMP it; that driver then **calls the card's
firmware** — `LDA #$A3 / JSR $Cn0B` (write the format character), then
`JSR $Cn08` (read) — and parses the ASCII time string the firmware leaves
at `$0200`.

Slot ROM `$C400-$C4FF` (`ClockCard::buildRom`, used when no Thunderware
EPROM dump is present): signature bytes `$08, $28, $58, $70` at offsets
0/2/4/6, falling into `$Cn08` = `SEC` (read entry) and `$Cn0B` = `CLC`
(write entry), the Thunderware convention; the routine at `$Cn10` runs
TIME_READ → SHIFT → 40 CLK pulses over the emulated uPD1990AC and writes
`mo,dw,dd,hh,mm,ss` to `$0200`. Until 2026-10-20 the page held only the
signature and an `RTS` at `$Cn08`, so a card without its dump read no time.

**uPD1990AC bit-bang at `$C0C0`**:
```
write bit 0 = DATA_IN; bit 1 = CLK; bit 2 = STB; bits 3..5 = C0/C1/C2;
      bit 6 = IRQ enable ($40)
read  bit 5 = IRQ asserted; bit 7 = DATA_OUT (LSB of shift register)
```

Mode `0b011` = `MODE_TIME_READ`: arm via `$C0C0=$18`, pulse STB
(`$1C`) to latch host time into the **40-bit** shift register, drop
STB, read bit 7 + pulse CLK (`$1A`/`$18`) **40** times → **5** bytes
(sec, min, hour, day, `(month<<4)|dow`) — **there is no year byte**.
Mode `0b010` = `MODE_TIME_SET`: load 40 bits via DATA_IN + 40 CLK,
then STB-in-TIME_SET commits via `commitTimeSetFromShiftReg()`. Three
things the data sheet says about that commit, all three wrong in POM2
until 2026-11-01 (`docs/audits/parite-upd1990a-2026-11-01.md`): **a Time
Set holds the counter** — p. 797, it does "hold the Time Counter. By
setting other command of group '0', the Time Counter is released" — so
the set instant is stored and the offset to the host clock is only taken
at the next Hold, Shift or Time Read (POM2's clock used to keep running
in between); **the written weekday and a Feb 29 are honoured** — p. 792,
the chip "counts independently the month, date, day of the week", p. 795
"it is possible to set calendar FEB. 29" — so `chipFieldsToTime` picks
the year nearest the host's in which the written date exists and falls on
the written weekday, instead of `mktime` with the host year (which
rewrote the weekday and turned a Feb 29 into Mar 1 — and ProDOS derives
the year from the weekday); and **a Register Hold leaves TP alone** —
p. 796, "the command of the group '0' can change the group '0' function
mode only"; p. 797, TP goes back to 64 Hz only "when TEST MODE is
released by Register Hold". The chip has no year counter; the guest never
sees the year POM2 picks. The held instant travels in the snapshot (a
9-byte CLK1 tail; `SessionSnapshot.cpp` accepts both sizes).

*This paragraph said 48 bits, 6 bytes and a year until 2026-11-01; the
code always did 40/5/none.* NEC's own data sheet settles it — `uPD1990AC
Serial I/O Calendar & Clock CMOS LSI`, pp. 792-805 of the `1983 NEC
Integrated Circuits for Consumer Use` data book (bitsavers,
`components/nec/_dataBooks/`). Fig. 1 is headed **"40 Bit Shift
Register"** and lays out ten nibbles — month (**hexadecimal**, not BCD:
*"Binary Coded Decimal (except 'Month' which is Hexa-Decimal Code)"*),
day of week, ten's/unit of days, of hours, of minutes, of seconds —
output *"from LSB of Second"*. The command table on p. 796 is POM2's
mode decode byte for byte: `000` Register Hold (DATA OUT = 1 Hz, TEST
released), `001` Shift (DATA OUT = LSB), `010` Time Set & Counter Hold
(LSB), `011` Time Read (**0.5 Hz**), `100`/`101`/`110` TP = 64/256/2048
Hz (each releasing TEST), `111` TEST. It also states the rule POM2
models: *"Groups '0' and '1' hold their functions independently"*, so a
group-0 command cannot move the TP rate.

**Two divergences, stated rather than guessed.** The power-on TP rate is
**not in the data sheet** — POM2 takes MAME's (`device_start`: `m_c = 0`,
REGISTER_HOLD divider), and a guest that cares must latch a TP command.
And POM2's calendar is **Gregorian where the chip's is not**: NEC says
*"the correction for length of the month is automatically performed and
leap year is not automatically performed. But it is possible to set
calendar FEB. 29, and the day after, it will be Mar. 1."* POM2
synthesises the nibbles from the host clock on every read, which is the
one thing that makes its clock survive a rewind.

**TP interrupts** (POM2-original — MAME's `a2thunderclock.cpp` never
binds `tp_callback`). Wiring per ThunderClock Plus manual ch. V:
`$C0n0` bit 6 (`$40`) is enable latch; TP rising edge sets request FF
→ `assertIrq(true)` while enabled; **any** device-select read/write
clears request (enable latch persists, periodic source keeps ticking);
read `$C0n0` bit 5 = "interrupt asserted" flag; RESET disables.
Rates decode latched C0/C1/C2 on STB rising edge: dividers 512/128/16
against the 32.768 kHz XTAL → **64/256/2048 Hz** (modes 4-6); code 7 is
**TEST**, not a 4096 Hz tap — `ClockCard.cpp` says why (MAME `stb_w` maps a
parallel C=7 to MODE_TEST; the firmware never offers 4096). Plus 64 Hz when
a REGISTER_HOLD releases TEST, and only then (data sheet p. 797). Interval timers (1/10/30/60 s, modes
8-15) need uPD4990A 4-bit serial, unreachable on parallel uPD1990AC —
not modelled. Pinned: `clock_card_smoke` (TP rates, IRQ enable, bit-5
flag, reset). **The half-period is held in 1/256ths of a cycle**: the exact
value is fractional — 249.69 cycles at 2048 Hz on NTSC — and the chip's TP
comes off its own 32.768 kHz crystal, so it is a real-time reference.
`tpHalfPeriodQ8For` is the one derivation for `setTpRate`, `setCpuClock`
and the snapshot loader; the two int32 snapshot slots keep their size and
position. The pin's tolerance is one pulse per emulated second, on NTSC and
PAL. History: CHANGELOG 2026-09-09 (bug hunt #14).

**CLK shifts in MODE_SHIFT only** (MAME `upd1990a.cpp:393`). POM2 used
to shift in every mode, on the belief that ProDOS clocks the bits out in
MODE_TIME_READ. It does not: ProDOS calls the card's firmware, which strobes
TIME_READ (`$18`) and then SHIFT (`$08`) before its first CLK (`$C951` in
the U9 v1.3 EPROM), as does POM2's synthetic ROM. DATA_OUT follows the mode
too: the register's LSB in SHIFT / TIME_SET, a 1 Hz square wave in
REGISTER_HOLD, 0.5 Hz in TIME_READ (512 Hz in test mode). Pinned:
`testShiftOnlyInShiftMode`.

**Optional real ROM dump.** Drop `roms/thunderclock_u9_v1.3.bin` (also
accepted: `thunderclock_u9.bin`, `thunderclock.rom`,
`Thunderware_REV_1.3_ROM_U9.bin`) and `ClockCard` swaps the synthetic
slot-ROM stub for the dumped U9 EPROM. Accepts 256 B (slot ROM only)
or 2 KB (slot ROM + $C800 expansion ROM mirroring the same chip into
both windows so the firmware's $C8nn JMP continuations resolve).
Source: markadev/AppleII-RevEng/Thunderware-Thunderclock-Plus. The
load path validates the $08/$28/$58/$70 ProDOS signature at
offsets 0/2/4/6 and falls back to the synth ROM if absent.

### //c on-board IWM vs the slot-6 Disk II

**The hub releases a deselected 3.5" drive** *(2026-09-08, bug hunt #6)*.
MAME's `recalc_active_device` ends with an unconditional `set_floppy(...)`,
nullptr included; POM2 splits the two form factors across `setFloppy` /
`setSony35`, so `SmartPortHub::recalcActiveDevice` calls
`IWMDevice::releaseSony35()` when the MIG routes away from a Sony: it
flushes the burst in flight to the drive it belongs to, then detaches,
leaving `disk_` (DiskIICard's) alone. Pinned by `iwm_stale_sony`: the same
burst changes 1 513 cells of a selected drive and none of a deselected one.

`MemoryProfile_IIcClass.cpp` (`ioReadIWM` / `ioWriteIWM`) mirrors
`$C0E0-$C0EF` into the on-board IWM — but **only on the //c+**
(`isPlus_`), and that gate is load-bearing. (A 32 KB plain //c routes the
same switches to `IIcExternalSmartPort`'s own register tracker instead —
§ The //c external 3.5" port — never to the `IWMDevice`.)

MAME wires `A2BUS_IWM` at sl6 for 32 KB //c-class machines as *the*
controller, replacing the Disk II. POM2 does not: `iwmAuthoritative`
leaves the slot-6 `DiskIICard` (the MAME-parity LSS) answering for 5.25"
media. So on a plain //c the mirror contributed **no data path** while
still running the IWM's own phase/motor handling — a second controller on
the same soft switches. Two controllers stepping one drive drifts the
head, and DOS 3.3 RWTS then loops in seek/retry (`$B948-$B956`, head
oscillating between the target track and 0).

The symptom surfaced in another subsystem — Print Shop on a //c printed
nothing (history: CHANGELOG) — worth remembering when a //c bug looks like
it belongs to whatever noticed it first.

Pinned by `iic_diskii_no_iwm_conflict` (plain //c must not claim — or
even tick — the IWM; //c+ must still route to it).

**`DiskIICard::setIwmHost` — the other half of that gate** *(2026-09-07)*.
The card carries a small set of hooks that exist **because** the //c-class
machines put an IWM behind the same soft switches: `$C0nE` returning
`wpt | iwmMode`, the `$C0nF` mode latch, and the `$C0nC` write-handshake
read. A real Disk II controller has no mode register at all (MAME's
`wozfdc` has no such state), so on a ][+ or a //e those hooks were answering
for hardware that is not there: a `STA $C08F,X` latched guest data and the
next `$C0nE` read handed it back. `setIwmHost(bool)` (`DiskIICard.h:408`)
gates all three, and `SlotCardFactory.cpp:128` sets it from
`profileConfig(request.profile).noPhysicalSlots` — the //c and //c+ are
exactly the IWM-host class. The flag **defaults to true** so a hand-built
card in a test keeps the old behaviour, which is what `iicplus_boot35`
relies on; only the factory path narrows it.

Two smaller wozfdc-parity fixes landed with it: the `$C0nC` read in write
mode no longer skips `lssSync(1)` (`wozfdc.cpp:206-212` ends *every* even
offset with it), and the phase-1 write interlock is modelled —
`writingInhibited()` (`DiskIICard.h:866`) is MAME's
`floppy_image_device::writing_disabled`, `m_wpt || (m_phases & 2)`
(`floppy.cpp:1254-1259`): a drive whose phase-1 coil is energised cannot
write, which is how the //c's firmware parks a head safely.

**`m_phases` is the DRIVE's copy** *(2026-09-16)*. MAME forwards the phase
latch to the selected floppy only `if (active)`, and each floppy keeps what
it last received. `DiskIICard::drivePhases_` is that copy, set in
`seekPhaseW`; `writingInhibited()` and `senseWriteProtect()` read it, not
the controller's live `phaseOn`. So a phase toggled with the motor off, or
while the other drive was selected, never reaches the sense line — and the
legacy gate, which stepped the head with the motor off, now calls
`seekPhaseW` only while `motorOn` (`diskii_empty_drive`). Not in the
snapshot blob: a load rebuilds it from the latch when the controller is
enabled.

**…except that an IWM hands the selected drive the live lines**
*(2026-10-24)*. That copy is the Disk II controller's rule (`wozfdc`). An
IWM ends `set_floppy()` in `update_phases()` (MAME `iwm.cpp:111`,
`applefdintf.cpp:97-101`): when the motor comes on from idle, and when the
drive select moves under a running motor, the newly selected drive receives
the phases as they stand. `DiskIICard::iwmSelectsDrive()` does that while the
card is an IWM host (`setIwmHost`, the //c and //c+). Without it the //c+
ROM's slot-6 block driver — which drops the four phases with the other drive
selected (bank 1 `$EAAD`), then selects drive 1 and reads the sense at
`$F485` — saw phases 1+3 left over from its drive-type probe and answered
STATUS `$2B` on a writable disk. Pinned in `pom2_core_api` (`testIIcPlus`).

**A step cancelled by its opposing magnet** *(2026-09-16)*. The one
deliberate divergence from MAME's `seek_phase_w`, which moves the head the
instant a pattern is energised. `seekPhaseW` remembers the last move
(`lastStep_`); when 0x5 or 0xA (opposing magnets) arrives on the same drive
less than `kStepperResponseCycles` (256 CPU cycles, a quarter of a
millisecond) later, the rotor never left: the head goes back and the click
is never sent (the sound is emitted when the next pattern confirms the
step). The //c's SmartPort firmware needs it — its addressing routine
(`$CA80`) raises PH1, then PH3 four cycles later, and with drive 1 still
coasting that walked the internal head two quarter-tracks every call. Real
seeks never energise opposing magnets. Whether iron agrees is the one open
question (`docs/backlog/validation.md` § VALIDATION-001). Pinned in `diskii_motor_coast`. The //c's port also
claims only with drive 2 selected (`IIcExternalSmartPort::addressed`, the
rear connector being the drive-2 enable), so a 5.25" program on drive 1
that energises PH1+PH3 keeps its reads.

### Host sockets (POSIX / Winsock)

`src/SocketCompat.h` is the ONE place that answers "POSIX or Winsock?".
Its consumers — `W5100Device` with `W5100HostSockets` /
`W5100NameResolver` (Uthernet II TCP/UDP/DNS), `SuperSerialTcpTransport` (the
SSC telnet bridge), `AiControlServer` (HTTP control API), `SpTcpTransport`
(the FujiNet SP-over-SLIP TCP pipe), `FujiNetNetDevice`, `TnfsClient` and
`NatHostSockets` (the built-in NAT) — and `SocketUtil.h` (the accept/SIGPIPE idioms) is built on top of it.
`POM2_HAS_SOCKETS` is now 0 for **Emscripten only**; Windows is a full
host-socket target since 2026-08-01.

Winsock is the same stack behind a different API, and its differences are
**silent** — code that compiles clean against it can still be wrong.
Seven traps, each removed by a helper rather than by remembering:

| # | Trap | Helper |
|---|---|---|
| 1 | `SOCKET` is **unsigned**; failure is `INVALID_SOCKET`, not -1 — so `fd >= 0` is always true and `fd = -1` marks a socket *valid* | `socket_t`, `kInvalidSocket`, `isValidSocket()` |
| 2 | Errors bypass `errno` (`WSAGetLastError`, `WSAEWOULDBLOCK`, no `strerror`) | `lastSocketError()`, `errWouldBlock/InProgress/Interrupted()`, `socketErrorText()` |
| 3 | `close()` closes a CRT fd, not a socket; no `fcntl(O_NONBLOCK)` | `closeHostSocket()`, `setNonBlocking()`, `shutdownBoth()` |
| 4 | The stack needs `WSAStartup` before the first call | `ensureSocketStack()` |
| 5 | A member `closeSocket()` shadows a namespace-scope one — class scope wins, `socket_t`→`size_t` converts silently, infinite recursion | the helper is named `closeHostSocket`, deliberately |
| 6 | `SO_REUSEADDR` on Winsock lets another local process hijack a listener | `setListenerBindPolicy()` |
| 7 | Winsock reports datagram-scoped errors (`WSAEMSGSIZE`, ICMP-derived `WSAECONNRESET`) on unconnected UDP | `errDatagramDiscard()`, `disableUdpConnReset()` |

Trap 5 is not Winsock's fault and bit this port anyway: `W5100Device`
already had a chip-level `closeSocket(size_t)` (the CLOSE command), so
`closeSocket(s.fd)` inside that class compiled clean and blew the stack —
caught by `uthernet2_w5100_smoke` as a segfault with 74 000 identical
frames.

**Readiness waits use `select()` on Windows, not `WSAPoll()`**, and the
reason is `W5100Device::poll()`: it waits for WRITE on a socket with a
non-blocking connect in flight and must learn about a *refused*
connection, not only a successful one. On Winsock the documented channel
for that is `select()`'s `exceptfds`. A wait that could only report
success would leave a guest polling `SN_SR` forever on a refused
connection. `waitSocket()` folds the exception set into "ready" so the
caller does what it does on POSIX: wake, then ask `getsockopt(SO_ERROR)`
which of the two happened (`connectResult()`).

Two more Windows-only details worth keeping: `SO_RCVTIMEO` takes a
`DWORD` of milliseconds there, **not** a `timeval` (passing a timeval is
accepted and then read as garbage), and there is no `SIGPIPE`, so
`disableSigpipe`/`sendNoSignal` are no-ops. `inet_ntoa` is avoided
entirely (static buffer, two threads logging at once splice each other's
addresses; MSVC deprecates it) in favour of `peerAddressText()`.

Verification is by **cross-compilation**: `x86_64-w64-mingw32-g++
-fsyntax-only` over every `src/*.cpp`, which is what proves the include
order is safe in the big consumers too. `SocketCompat.h` turns the one
remaining ordering hazard — a TU that pulled `windows.h` in first, so
winsock v1 is already loaded — into a single `#error` instead of fifty
redefinition errors.

### No-Slot Clock (`NoSlotClock` — DS1216E SmartWatch)

The DS1216E is a 28-pin socket that physically sits *under* a ROM chip and
intercepts reads to it — the canonical "clock without using a slot" for a //c
(no expansion slots) or for any //e / II+ owner out of slots. POM2 models the
full chip: `src/NoSlotClock.h/.cpp`, MAME ref `ds1215.cpp`, protocol read off
**Dallas's own data sheet** — `DS1216E SmartWatch ROM 64/256K`, pp. 5-22..5-25
of the `1992 Dallas Semiconductor Product Data Book` (bitsavers,
`components/dallasSemiconductor/_dataBooks/`) — and cross-checked against
AppleWin's `NoSlotClock.cpp`. On by default (`nsclock_enable`), and a no-op for
software that never walks the magic key.

**Protocol.** The host drives the chip through *addresses*, not data. A2
selects the operation and A0 carries the payload bit:

- **A2 = 0** — "write" cycle: feed the next bit of the 64-bit magic key, taken
  from A0 (so `$F800` sends 0, `$F801` sends 1, …). 64 consecutive matches
  move the chip into clock-readout phase.
- **A2 = 1** — "read" cycle: emit the next clock-register bit on D0. During
  pattern-matching a read instead **resets** the matcher.
- A single wrong A0 bit **disables further writes** and the matcher stays dead
  until a read (or a reset) clears it. The data sheet's own words, under
  OPERATION: *"If a match is not found, the pointer does not advance and all
  subsequent write cycles are ignored"*, and *"if a read cycle occurs at any
  time during pattern recognition, the present sequence is aborted and the
  comparison register pointer is reset"*.

The key itself is Figure 1's `C5 3A A3 5C C5 3A A3 5C`, *"sent to the
SmartWatch LSB to MSB"* — **read the figure, not the prose NOTE under it**,
which lists only seven bytes (it drops the first `A3`).

**The eight registers**, stepped *"starting with bit 0 of register 0 and ending
with bit 7 of register 7"*, BCD: `0` hundredths of a second, `1` seconds, `2`
minutes, `3` hour, `4` day of week, `5` date, `6` month, `7` year. Register 3
carries the **12/24-hour mode in bit 7** (high = 12-hour, and then bit 5 is
AM/PM with high = PM; in 24-hour mode bit 5 is the second 10-hour bit). POM2
masked that register with `0x3F` and called bits 7-6 reserved until
2026-11-01, so a 12-hour `SET TIME` of 3 PM (`$A3`) landed as 23:00. Pinned
`no_slot_clock_smoke` → `testTwelveHourMode`.

**One divergence POM2 keeps on purpose:** bits 4 and 5 of the DAY register are
the RESET-pin enable and the oscillator control (*"when set to logic 1, the
oscillator is turned off"*), and the data sheet says both ship as 1. POM2 reads
them back as 0 — the state of a running clock whose RESET pin is live — and
ignores them on a write, so a guest cannot stop POM2's clock the way it could
stop the chip's. Honouring the oscillator bit would let any driver that writes
the day register with bit 5 set freeze the user's clock, and no Apple II NSC
driver POM2 has read does that deliberately.

Reads and writes drive the *same* matcher, because the key bit rides on the
address and R/W is irrelevant to it (AppleWin's `CNoSlotClock::Write(address)`
calls the identical pair). POM2 hooks both: some NSC drivers feed the key with
`STA`, and with only a read hook they never unlock the clock.

**Where the hook sits depends on the machine** — the chip is under whichever
ROM the era's drivers probe:

| Machine | Window | Why |
|---|---|---|
| II / II+ | `$F800-$FFFF` (Monitor ROM), gated on LC-ROM-mapped | no internal slot-3/8 ROM to hide under; matches AppleWin's `!SW_HIGHRAM && !SW_WRITERAM` |
| //e, //c-class | `$C300-$C3FF` and `$C800-$C8FF` | where the ProDOS NSC **drivers** actually scan (AppleWin `IsPotentialNoSlotClockAccess`) |

**What actually probes it, checked against the real drivers** (2026-09-07,
ProDOS bug hunt). This table used to say "where ProDOS 8 ≥ 2.0.3 scans".
ProDOS 8 has **no built-in No-Slot Clock support at any version** — the only
clock driver built into ProDOS 8 (1.x, 2.0, 2.4) is the ThunderClock's; an
NSC needs a `.SYSTEM` driver. The two that exist, SMT's 1991
`NS.CLOCK.SYSTEM` (disassembled in bobbimanners/ProDOS-Utils) and a2stuff's
`prodos-drivers` rework, probe identically: slot ROMs `$C300..$C700` first
(`LDA $CFFF / STA $Cn00 / LDA $Cn04`, key walk on `$Cn00,Y`, data on
`$Cn04`), then `$C800-$C805` with INTCXROM forced on. So on a **//e** the
chip is found at the first place looked, `$C300`, and the driver prints the
date it read. On a **II+** neither driver ever touches `$F800`: a chip under
the Monitor ROM is unreachable by the ProDOS software that exists. That is
not how a II+ was fitted anyway — the SmartWatch went into the 24-pin ROM
socket of a peripheral card (Grappler+, Videoterm, Super Serial), which is
exactly the case the slot scan was written for.

**So the chip can also sit under a slot card's ROM** (`NoSlotClock::setSlot`,
setting `nsclock_slot`, default **1** — the fresh-install Grappler+; the
No-Slot Clock panel has the combo). `Memory` intercepts that slot's
`$Cn00-$CnFF` reads and writes (`memReadSlow`'s slot-ROM tail and the
`slotRomWrite` branch of `memWriteSlow`) only while a card is plugged there:
the chip needs a socket. The motherboard placement stays too — the //e
drivers scan `$C300` and the DOS 3.3-era II+ patches read the Monitor ROM —
so both windows answer, and this section says so rather than pretending one
chip decodes both. The chance of a card's own firmware walking the 64-bit
key by accident is nil, which is why the real chip could live under a running
ROM in the first place. All three cases are pinned by
`no_slot_clock_prodos_driver` (//e at `$C300`; II+ motherboard-only *Not
Found*; II+ with the chip under slot 1 found at `$C100` on the driver's
second probe), which boots ProDOS 2.4.3 and runs the a2stuff driver from a
second drive (the drivers disk is not redistributed — the test SKIPs without
it and its header says where it comes from).

That split is why `Memory`'s inline ROM-read fast path carries
`!(noSlotClock_ && !iieMode && addr >= 0xF800)` (`Memory.h:421`) — it only has
to step aside for the II/II+ window; the //e / //c hooks live inside the
INTCXROM / SLOTC3ROM branches, and the //e `$C100-$CFFF` fast path that
serves those (`Memory.h:446-447`) is skipped whenever a No-Slot Clock is
fitted (`!noSlotClock_`).

Time source is injectable (`NoSlotClock::TimeFn`) so the test can pin a
deterministic clock. Pinned by `no_slot_clock_smoke`
(`tests/no_slot_clock_test.cpp`).

### AI control server (`AiControlServer`)

**`GET /mem` takes `bank=cpu`, and an unknown bank is a 400** *(2026-09-09,
bug hunt #16)*. `bank=cpu` is the 6502's view (`peekCpuView`, paging and
the LC latches resolved, no side effect) — the only spelling that reaches
Language-Card RAM, since the raw main array holds the ROM image at
`$D000-$FFFF`; `main` and `aux` are the raw arrays; the POST twin refuses
`cpu` because a write is bank-explicit by design and refuses any other
unknown bank too. Pinned by `ai_control_mem_bank`. `POST /cpu` validates all
supplied registers before changing any: `pc` is 0–65535, A/X/Y/P/SP are
0–255, and malformed or out-of-range values receive 400. The older masking
report is superseded. `/screen.ppm` and `/status` are GET-only (405
otherwise, UI-003). The former flat-bus write-watch, explicit-step
PC attribution and step-over transient findings were corrected in the current
debugger; see [bank-aware debugging](docs/debugger-banks.md). `/status`'s
`disks` lists the Disk II only; block images have a separate
`block_storage` array, floppies a `floppy_storage` one.

**`POST /mem`, JSON escapes, `/eject`** *(2026-09-08, bug hunt #7)*.
`POST /mem` stores with `writeRamUnchecked` (or into `auxDataMutable()` with
`bank=aux`), never through `memWrite`, so 80STORE/RAMWRT cannot reroute a
poke. `jsonParseValueAt` decodes `\uXXXX` (surrogate pairs too, lone halves
→ U+FFFD, output UTF-8) — the only legal spelling of a control byte and
what `json.dumps` emits for non-ASCII. `/eject` on a bay with no medium
answers 400 (and leaves the rewind ring alone). Pinned in
`ai_control_server_smoke`.

**Auth details** *(2026-09-08, bug hunt #5)*. `Host: localhost` (any case,
with or without port, with or without the trailing dot) passes the
rebinding fence: RFC 6761 § 6.3 forbids a resolver from ever sending it to
DNS, so it is the one name that cannot be rebound. Header values lose their
*trailing* optional whitespace as well as the leading (RFC 7230 § 3.2). And
`--ai-control` never persists itself: `MainWindow::aiControlFromCliOnly_`
marks a listener the CLI started, `persistSession` skips
`ai_control_enable` / `ai_control_port` for it, and a panel Start or Stop
clears the mark — a boot flag is a per-run request. Pinned in
`ai_control_server_smoke::testAuth`.

**Bug hunt 2026-09-17**: a request with `Transfer-Encoding` is refused (a
chunked body used to read as empty, so `/reset {"kind":"soft"}` ran a HARD
reset), `Content-Length` must be all digits, and only a native client's
token guess counts toward the 429 brake — a browser page (`Origin`) or a
rebound `Host` is refused by policy and no longer keeps the real agent locked
out (`AiControlServer.cpp:589-614`, `:843-853`).

**Bug hunt 2026-10-23**: "no `Origin`" was not "not a browser". A cross-site
no-cors GET or HEAD — `<img src="http://127.0.0.1:6503/status">` on any open
page — carries no `Origin` and the real loopback `Host`, so it passed
token-less auth and, with a token set, counted toward the brake and kept the
agent at 429. `requestFromBrowser` also reads the Fetch metadata headers
(`Sec-Fetch-Site`, `Sec-Fetch-Mode`) every current browser sends and no native
client does. And `POST /reset` with a body but no readable `kind`
(`{'kind':'soft'}`, `kind=soft`) is a 400; only an empty body or `{}` means
the default hard reset.

An HTTP/1.1 listener on **loopback only** (`INADDR_LOOPBACK`, default port
**6503** — deliberately one off the SSC's 6502) that lets an external process
drive POM2 the way a human drives the UI. Written for AI agents: `curl` or an
MCP driver types at the keyboard, resets, mounts disks, peeks/pokes RAM, takes
snapshots and grabs the framebuffer. Inspired by `paleotronic/microm8-cln`
(`remint/`, `fastserv/`).

**Off by default** — three settings keys gate it: `ai_control_enable`,
`ai_control_port`, `ai_control_token`. Authentication is an optional shared
secret in an `X-POM2-Token` header; with an empty token configured, requests
are accepted unauthenticated, on the grounds that a loopback-only listener
limits exposure to local processes.

**The auth model** *(2026-09-07; history: CHANGELOG)*:

- **The rebinding fence runs in both modes.** The loopback `Host`
  requirement (`hostHeaderIsLoopback`, `AiControlServer.cpp`) is the
  **first** test in `checkAuth`, before the token branch — a token is a
  secret, not an origin proof.
- **No CORS header is emitted anywhere** — a native client needs none, and
  `Access-Control-Allow-Origin: *` would make a cross-origin brute force
  readable. The compare is constant-time (`checkAuth`, `:750-798`), and
  `kAuthFailureLimit = 5` failures inside `kAuthWindowMs = 5000` arm a 429
  lockout for the rest of the window (`authBackoffArmed` /
  `noteAuthFailure`, `:263-300`), so a human-typed secret cannot be ground
  down. The panel's **Generate** button — `generateToken()` (`:302-314`)
  draws 32 characters from a 31-symbol ambiguity-free alphabet (~160 bits)
  out of `std::random_device` — and it warns below `kMinTokenLength = 16`.
- **`--ai-control` honours the configured token.**
  `MainWindow::startAiControlFromCli` (`MainWindow.cpp:965-1004`) uses
  `ai_control_token`, with `$POM2_AI_CONTROL_TOKEN` overriding it; with
  neither set it runs the way the panel does — token-less on loopback behind
  the fence — and **says so in the log**.

The other half of this threat model is not in this file: the **emulated
machine** was inside the loopback perimeter, through the Uthernet II's host
sockets and through libslirp's router. Both are fenced by default now
(§ [Uthernet II](#uthernet-ii-w5100), § [Network
backends](#network-backends)); the fences belong to this listener's threat
model, not to the cards'. Pinned by
`ai_control_server_smoke::testAuthHardening`.

Endpoints (the header comments on `AiControlServer.h` and
`AiControlServer_Printer.cpp` describe the exact JSON shapes; the routing in
`AiControlServer.cpp` is what is served; the header is a compact overview,
while this table and the handler implementations give the detailed contract):

| Route | Verb(s) | Does |
|---|---|---|
| `/status` | GET | profile, cpu_mode, mode, cycles_per_frame, CPU regs, Disk II disks, block-image persistence (`block_storage`), floppy persistence (`floppy_storage`) |
| `/disk/sync` | POST | flush mounted HDV/CFFA/SmartPort block images and every mounted 5.25"/3.5" floppy; waits for host-file commits, HTTP 500 on failure; no body required |
| `/cpu` | GET / POST | register dump / set any of `pc`,`a`,`x`,`y`,`p`,`sp`; validate all supplied values before mutation |
| `/mem?addr=N&len=N[&bank=main\|aux\|cpu]` | GET | hex read, length 0–4096, clipped at `$FFFF`; `cpu` resolves the current CPU view without bus side effects |
| `/mem?addr=N[&bank=main\|aux]` | POST | `{"data":"A90060"}` writes explicit RAM bytes below `$C000`; rejects `cpu`, unknown banks and writes crossing into I/O/ROM |
| `/reset` | POST | `{"kind":"soft\|hard\|cold"}` — the three verbs in [CLAUDE § Reset](CLAUDE.md#reset-architecture) |
| `/keyboard` | POST | `{"text":…}` / `{"raw":…}` → the paste queue |
| `/disk`, `/eject` | POST | insert / eject by `{slot, drive, path}`; the endpoints drive the **primary** (lowest-slot) Disk II — `slot` may be omitted, and when given must match that card's real slot (validated and echoed back; a hard-coded "6" used to touch the slot-5 primary while confirming slot 6) |
| `/snapshot/save`, `/snapshot/load` | POST | save path **must** end `.pom2snap` so an agent cannot clobber an unrelated file; load magic-byte-checks the blob |
| `/session/save`, `/session/load` | POST | `{"path":"game.pom2session"}`; save captures the supported machine/media bundle atomically, load reconstructs profile, firmware and cards after detached validation; desktop loads use the UI owner-thread queue. See [session limits](docs/session-format.md) |
| `/speed` | POST | `{"cycles_per_frame":N}` (1–2000000) or `{"preset":"1x\|2x\|max"}`; 1x/2x follow active PAL/NTSC timing, max selects 1000000 cycles/frame |
| `/screen.ppm` | GET | binary PPM of the live framebuffer |
| `/screen/text` | GET | JSON of motherboard text RAM (`text`, `columns`, `rows`, `first_row`, `page`, `source`) |
| `/mouse` | POST | `dx`/`dy` clamp to ±127/call; `x`/`y` override the corresponding delta as 8-bit counters, `btn` sets the button; deltas start from the card's own counter (the one the GUI also feeds), so the two never fight; `reset` is accepted and does nothing; supports both Mouse Cards and the //c IOU mouse |
| `/printer-port[?slot=N]` | GET / POST | the printer side of one slot, or of every `ssc`/`grappler`/`grappler1`/`pic` slot / `{"slot":N,"set":"k=v,…"}`, the `--printer-port` option language |
| `/slot-log?slot=N` | GET / POST | drain slot N's bus-access log / `{"slot":N,"enable":1[,"capacity":C]}` (capacity 1-4194304) or `{"slot":N,"enable":0}` |
| `/printer/spool?slot=N[&from=K]` | GET | bytes the card in slot N sent its printer since byte K (hex), plus the next cursor — see [printer-detection § 12](docs/printer-detection.md#12-pom2s-controls-cli-http-library) |

JSON successes include `"ok":true`; failures include `"ok":false` and an
`error` string. `/screen.ppm` returns binary PPM instead. Use the documented
methods: every endpoint answers any other one with 405 (pinned by
`ai_control_server_smoke`).
Requests are limited to a 64 KiB preamble and 1 MiB body; chunked request
bodies are refused. File paths are canonicalised (a final-component symlink is
refused) and must then land in one of three places (`safeCwdRelativePath`):
the working directory, but only when it is not `$HOME` or above it (a Finder
launch runs from `/`, a desktop AppImage from `$HOME`); the per-user data
directory (`pom2::userDataDir()`), for reading and writing; and, for reading
only (`/disk`, `/snapshot/load`, `/session/load`), the executable's directory
and its parent — the install tree and its bundled disks. A disk mounted from
there follows the normal media write policy like any other.

For example, with the server running on its default port:

```sh
curl http://127.0.0.1:6503/status
curl 'http://127.0.0.1:6503/mem?addr=768&len=16&bank=cpu'
curl -X POST 'http://127.0.0.1:6503/mem?addr=768&bank=main' \
  -H 'Content-Type: application/json' -d '{"data":"A90060"}'
curl -X POST http://127.0.0.1:6503/disk/sync
```

Add `-H 'X-POM2-Token: YOUR_TOKEN'` when configured. `/disk` and `/eject`
use zero-based Disk II drive numbers (0/1); they do not provide generic
Sony/SmartPort bay mounting. `/disk/sync` does cover mounted block and floppy
image persistence, but does not enable host-folder synchronization or write
detached session disks to files. `/speed` changes the cycle budget; it does
not expose the CLI's unpaced `--cpu-max` switch. No HTTP run/pause/single-step
route is currently registered.

`/keyboard` accepts nonempty `text`, `raw`, or both (text is queued first).
Text follows clipboard normalization: CR/LF/CRLF become CR, controls below
`$20` other than CR/tab are dropped, supported UTF-8 characters are transliterated and
II/II+ lowercase folds to uppercase. Raw input is a JSON string of key bytes,
not hexadecimal: bytes are masked to 7 bits without text filtering, line-ending
normalization or case folding. Both share the paste capacity of 4096 pending
characters, including the occupied latch, and may truncate. A successful
response's `queued` counts accepted output characters; zero is possible when
full. It does not mean the guest consumed them. Clearing the strobe permits
the next `$C000` read to promote a queued character.

`GET /screen/text` requires the same authentication as other routes and rejects
POST with 405. It does not require a renderer. Response fields are `ok`,
`source: "apple_text_memory"`, `text` (JSON-escaped ASCII), `columns` (40/80),
`rows` (24/4/0), `first_row` (zero-based, 20 in mixed mode, otherwise 0) and
`page` (1/2, the resolved video page). Rows end in `\n`; trailing spaces are
removed, blank rows preserved. Pure graphics returns `text: "", rows: 0`.
The controller lock covers RAM capture, then is released before socket I/O.
The shared decoder also serves File → Copy screen text and headless
`--screen-text` (`--text-dump` alias). It uses video aux bank 0, not the CPU's
selected RamWorks bank. This is current motherboard text state, not OCR:
custom character ROMs, video-card RAM and per-scanline mode splits are outside
its scope; MouseText is `?`.

`/screen.ppm` renders the current emulated framebuffer and returns a P6 header
followed by width × height RGB triplets, with no alpha channel. Read the
dimensions from the header: video modes and card displays can differ. The
capture excludes window chrome and panels. OE-GPU composite mode uses its
CPU demodulation path for capture rather than reading a GL window. A missing
attached display returns HTTP 503. For example:

```sh
curl --fail http://127.0.0.1:6503/screen.ppm -o screen.ppm
```

**Threading**: one worker thread, one client at a time. Each request takes
`EmulationController`'s state lock for exactly the slice that touches
CPU/Memory/slot state — the same rule the UI thread follows. `/keyboard` is
the exception and needs no state lock: `Memory`'s own paste-queue mutex covers
it.

Three rules the media handlers follow (2026-09-07):

- **No error reply is sent with `stateMutex` held** — a socket write has a
  4 s `SO_SNDTIMEO`, so a client that does not read would freeze the
  machine and the window. Every `sendJsonError` in `handleDiskInsert` /
  `handleDiskEject` is composed outside the lock scope.
- **A swap invalidates the rewind ring**, as the 19 host-side mount paths
  do (`invalidateRewindForMediaChange`): `ctrl_->rewind().clear()` under
  the same lock that performs the swap (`:1466`, `:1563`).
- **The card is re-checked for identity, not null.** The mount reads the
  file unlocked (the two-phase rule), and a profile switch or a Slot Config
  change may rebuild the slot meanwhile, so both handlers re-resolve the
  card and compare pointer *and* slot before committing.

The JSON parser is hand-rolled (`AiControlJson.h` `jsonParseValueAt`, shared with `AiControlServer_Printer.cpp`) — a
request reader, not a document parser, on the same "minimum external deps"
policy that kept the SSC's TCP listener to 200 lines. On Emscripten the whole
listener degrades to a stub (`start()` returns false) — see
[§ WASM socket stubs](#webassembly-browser-build).

### Host serial ports (`SerialPort`)

`src/SerialPort.h/.cpp` is to serial what `SocketCompat.h` is to sockets: one
compat pair covering POSIX `termios` and Win32 `DCB`, with no knowledge of what
speaks the protocol on the other end. POM2 had no serial code before the
FujiNet USB transport needed it — `SuperSerialCard` emulates a 6551 and bridges
it to *TCP*, it never opens a host device. `POM2_HAS_SERIAL` is 0 under
Emscripten only.

**Three traps it exists to remove**, all silent:

1. **The ESP32 auto-reset circuit.** Every ESP32 USB bridge wires **DTR → EN
   (reset)** and **RTS → IO0 (boot select)** through the two-transistor
   auto-reset circuit — that is exactly how `esptool` enters the ROM
   bootloader with no button press. An `open()` that lets the OS assert those
   at their defaults **reboots the user's FujiNet, or strands it in the
   bootloader, every single time POM2 opens the port**, and the symptom ("my
   FujiNet restarts when I launch the emulator") points nowhere near the
   emulator. `open()` de-asserts both before the first byte and clears
   **`HUPCL`**, so that *closing* the port — i.e. quitting POM2 — does not
   drop DTR and reset the board either.
2. **Raw mode is not optional.** SLIP frames carry `$11`/`$13`, which `IXON`
   eats, and `$0D`/`$0A`, which `ICRNL`/`ONLCR` rewrite. `cfmakeraw` plus an
   explicit re-clear of those flags; on Win32, `fBinary` with every flow-control
   field disabled.
3. **macOS: `/dev/cu.*`, never `/dev/tty.*`.** The `tty.` twin blocks on
   carrier detect, which a USB CDC device never raises, so the open never
   returns. `enumerate()` only ever reports `cu.*`.

Two smaller ones: Win32 needs the `\\.\` prefix or `COM10` and above resolve
to nothing, and on Linux a user outside the `dialout` group gets a bare
`EACCES` — `lastError()` spells out the fix rather than reporting "open
failed".

Enumeration prefers `/dev/serial/by-id/*` on Linux (those names survive a
replug; `ttyACM0` does not), `cu.usbmodem*` / `cu.usbserial*` on macOS, and
`HKLM\HARDWARE\DEVICEMAP\SERIALCOMM` on Windows.

Pinned by `tests/serial_port_test.cpp`, which uses a **pty pair**
(`posix_openpt`/`grantpt`/`unlockpt` yields a real slave device node). Honest
limit: a Linux pty has no modem-control lines — `TIOCMGET` fails on both ends —
so the harness pins the *termios* half of trap 1 (HUPCL clear, CLOCAL set) and
the binary round trip, and only asserts the DTR/RTS levels when the device
actually has them. The line-state half is on the manual checklist in
[docs/fujinet_plan.md](docs/fujinet_plan.md).

### 4play (`FourPlayCard`)

Port of MAME `src/devices/bus/a2bus/4play.cpp`. Four **digital** joysticks on
an Apple II, one byte each at `$C0nX`.

Why it exists at all: the Apple II's own game port is *analogue* and carries
two paddles, so two players with sticks is the ceiling and reading them means
timing an RC discharge ($C064-$C067). This card is four reads with no timing
and no calibration — which is how an Apple II gets four players.

**It is modern homebrew, not period hardware** (Lukazi, 2016; MAME's header
links the blog). So the software that uses it is the current Apple II scene —
worth stating plainly, because "MAME has it" and "there is software for it"
are different claims and only the first is automatic.

The whole device is `read_c0nx`: offsets 0-3 are players 1-4, everything else
is `$FF`. No write side, no ROM, no state — MAME's `device_start()` is empty.
The one trap is the bit layout (`4play.cpp:41-48`): everything is active HIGH
**except bit 5**, which is `IP_ACTIVE_LOW IPT_UNKNOWN` and therefore reads
back **set**. An untouched stick is `$20`, not `$00`; a test that assumed zero
would pass against a card that never updates.

| bit | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|---|---|---|---|---|---|---|---|
| | B1 | B2 | *always 1* | B3 | right | left | down | up |

**Threading follows `PaddleInputs`**: the four bytes are `std::atomic`, the UI
thread writes them from `pollJoystickAndPushToMemory`, the CPU worker reads
them in `deviceSelectRead`, and neither takes `stateMutex`. Host pads 1-4 map
to players 1-4 in order, with a 0.5 gate turning each analogue stick into
directions. The pad bound to the analogue game port keeps that job too — a
real desk with one stick and one card behaves the same way.

**Deliberately not in the snapshot.** Joystick position is host input, not
emulated state, exactly like the game-port paddles: a rewind must not put
somebody's thumb back where it was. `onReset()` is an explicit no-op for the
same reason, so the absence reads as a decision rather than an oversight.

Pinned by `fourplay_card`: the bit layout including the active-low bit, four
independent players, out-of-range players ignored rather than smearing into a
neighbour, offsets 4-15 reading `$FF`, and the whole thing again through a
real `SlotBus` at `$C0C0-$C0CF`.

### Memory Expansion Card — "Slinky" (`SlinkyCard`)

*(2026-10-16.)* Apple's 670-0024, ported from MAME
`src/devices/bus/a2bus/a2memexp.cpp` (`a2bus_memexpapple_device`). 1 MB behind
**one** 20-bit address register: `$C0n0-$C0n2` write its three bytes,
`$C0n3` reads/writes RAM with auto-increment, `$C0n2` reads with its high
nibble forced to `$F`, `$C0n4-$C0nF` are plain latches (:166-232). Until
2026-11-01 POM2 kept a second, write-side latch and a one-byte address write
reloaded the other two bytes from it rather than from the live register —
[B] the IIc Memory Expansion Card Reference Manual ch. 2 describes "a
20-bit address register ... automatically increments", one register; the
RamFactor manual v1.5 p. 45 warns that a partial write keeps "the previous
contents" of the other bytes. The ROM's own self-test at `$2050` does
`ORA #$F0 / CMP $C0n2`, so `$C0n2` must publish `$F0` after a reset too
(it read `$00`). `docs/audits/parite-a2memexp-2026-11-01.md`. Mask `$FFFFF`
(:130): MAME models only the 1 MB board, so no size setting — how a partly
populated card aliases is not sourced.

**Firmware: the real ROM, no fallback.** Apple 341-0344A
(`roms/slinky_341-0344a.bin`, 4 KB, CRC32 `1e994e17`, MAME's ROM_LOAD).
`$Cn00` page = `rom[n·$100 + low]` (seven per-slot copies, :238-247); the
card takes `$C800` and serves `rom[$800 + off]` (:253-260). It is a
SmartPort/ProDOS block driver (`$Cn07` = `$00`, `$CnFF` = entry) that formats
and serves the RAM itself, so ProDOS mounts a RAM disk with no driver
install (AppleWorks' RAM-disk support rides on the same thing). ROM-gated in
`SlotCardFactory`; the hand-written `SlotRomAsm` fallback was dropped because
the ROM ships and a synthetic one would have had to invent the volume layout.

**RamFactor.** MAME's `a2bus_ramfactor_device` is the same register model
(8 MB mask, no forced nibble, 8 KB ROM banked by `$C0nF` bit 0), so Slinky
software runs on both. Not modelled: no RamFactor ROM is shipped.

**State.** Volatile, like the board (no battery): never written to a file;
reset clears the registers, not the RAM (:155-159) — and a **power cycle
erases it**, [B] IIc manual ch. 1, "a loss of power will cause the contents
of the card to be erased": `onPowerCycle` refills the megabyte with `$FF`
(it used to survive a coldBoot). Snapshot/rewind carry it
**sparsely** — only 256-byte pages that differ from the `$FF` power-on fill —
so an idle card costs ~30 bytes a frame. Not an irreversible write, so the
rewind rule does not apply.

Pinned by `slinky_card` (registers; then the real ROM's STATUS / WRITE / READ
through `$CnFF` on a 6502, with the block found in the card's RAM — skips
without the ROM) and `card_snapshot_contract`.

### Apple II Workstation Card (`WorkstationCard`)

The board that put a IIe on LocalTalk. **It is a coprocessor, not a ROM
card** — a 65C02 of its own, 28 KB of RAM, a Zilog 8530 SCC, an interval
timer, and 64 KB of ROM banked into a 32 KB window. The Apple II never
executes that firmware; it reaches the card through a shared RAM page.

**The card's clock does not depend on the caller's slice** *(2026-09-09,
bug hunt #17)*. `M6502::run(n)` finishes the instruction it is in and
returns n..n+6 cycles, and the caller is `M6502::step()` →
`Memory::advanceCycles` → `SlotBus`, once per host instruction with that
instruction's 2-7 cycles; `cpuDebt_` carries the overshoot into the next
slice. The pin `workstation_card_pacing` asserts the invariant (the same
firmware costs the same Apple II cycles at every grain, spread < 1 %).
Recorded, not fixed: nothing is wired to the card's SCC — only
`setIntCallback`; `frameCb_`/`receiveFrame` have no owner, so the card
sends its LLAP frames into the void and can never receive one (two SCCs
back to back is the end-to-end shape). And the AppleShare disk never
reaches the card: "boots, does not netboot" is upstream, in the
ProDOS/SmartPort boot of that image, not in the card (measured: CHANGELOG
2026-09-09).

There is **no MAME oracle**: MAME has no Workstation Card at all. Every line
of the map in `WorkstationCard.h` was read out of the 341-0358-A dump with a
disassembler and then confirmed by *running* the firmware — the derivation is
in [printer plan 2 § 5.2](docs/printer_plan_2.md#52-the-memory-map-the-dump-implies)
and the header states the evidence per line. Two examples of the shape of that
evidence, because it is what makes the map trustworthy:

* **`$7A00` is five bits wide.** The card's own POST writes `$FF` into it with
  a `DEC` and then compares against `#$1F` (`$F131-$F139`). The firmware
  documents its own hardware.
* **`$7C00` is the ROM bank select.** Proved by a trampoline the firmware
  relocates *into RAM* at `$42D1`: `LDA $40BB / STA $7C00 / JSR $CC32 /
  LDA $029A / STA $7C00`. It has to live in RAM precisely because it switches
  the ROM out from under itself — which is also why the card crashed in the
  probe until the banking was modelled.

**The `$Cn00` page is a window on card RAM `$0200`, not a ROM page.** The
driver proves it: its own `$Cn00` code sets `$FB/$FC` to `$Cn00` and then
stores *through* it. What the guest reads there is what the card published,
copied out of ROM at boot (`$C0DA: LDX #$E3 / LDA $C3D9,X / STA $01FF,X`).
The correspondence is checkable — the driver reads `$Cn9A`, and `$029A` is
where the card keeps its ROM-bank value. `$C800-$CFFF` is a plain ROM slice
at file `$C800`, entered by the page's `JMP $CC00`.

**`advanceCycles` interleaves; the slice is correctness, not tuning.** The
slot bus hands out ~4096 cycles at a time. Running the card CPU for all of
them before the SCC moves makes the chip stand still for four byte-times while
the firmware burns the fixed poll budget of its self-test, and the POST then
fails on a timeout no real card would see. `kSliceCycles = 24` is below one
poll iteration. Widen it and `workstation_card_smoke` says so.

**What it costs**: a second 6502 at the Apple II's own rate, so roughly double
the emulation work while plugged. That is what a coprocessor board is.

**The host handshake works, and it is worth understanding once.** AppleShare's
`ATINIT` calls the card at `$Cn14` in ProDOS-MLI style —
`JSR $Cn14 / .BYTE cmd / .WORD block` — and POM2 services it: the AppleShare
IIe Workstation disk boots, passes the card's power-up diagnostics and reaches
its menu. The mechanism is that **the card rewrites the host's code**. It
releases the host's spin loops by writing `$38` (`SEC`) over the `$18` (`CLC`)
the host is executing in the shared page; it patches `$CnBB`/`$CnBC` — the
operands of the host's own `JMP` — to steer where the host goes next, and
`$CnC3`/`$C4`/`$C6`/`$C7`, the address operands of the host's block-move loop,
to say what it copies. Data crosses a byte at a time through `$CnEA` with
`$02A9` as the handshake.

**One number is easy to get wrong**: the `$C800-$CFFF` window is served
from file **`0xC400`**, not `0xC800`. With the wrong base the page's
`JMP $CC00` lands on a block-copy loop instead of the driver prologue and
the two CPUs deadlock with nothing pointing at the cause; only `0xC400`
completes a transaction, with no `$C08x` strobe modelling at all. A change
that unsticks a stuck system is not evidence that it is correct (history:
CHANGELOG).

`$C0nX` therefore still answers `$FF`, and `hostStrobeLog()` records what a
guest does with it. → `docs/backlog/cards.md` § CARDS-002

**Ctrl-Reset is a warm start; power off/on is a cold one** *(2026-11-29,
[audit](docs/audits/reset-wiring-2026-11-29.md) § 1)*. [A] The 820-0204-B
trace (markadev AppleII-RevEng @ `c36f316b`) sends edge pin 31 through a
TL7705 supervisor to `~{LRESET}`, which reaches the card's 65SC02, the U15
74HCT175 that holds the ROM-half bit (`$7C00`), and the ASIC — **not the
SRAMs**, which have no reset input. [C] The firmware relies on that: `$C0F9`
tests a warm-start mark at `$01FB-$01FD` (`$01FD = $01FC ^ $A5`) and takes
`JMP ($01FB)` at `$C103` when it holds, the cold path at `$C106` when it does
not; it also saves `$084E` and `$0AE4` on the stack around its RAM test. So
`onReset()` restarts the CPU (`M6502::softReset`: SP − 3, I set, D clear),
forces the upper ROM half and clears the ASIC's latches and timer ([F]
stand-ins, which the POST rewrites anyway) — and keeps the RAM.
`onPowerCycle()` zeroes the RAM ([F]: SRAM power-up content is undefined;
zeros fail the mark), loads POM2's power-on registers, then calls
`onReset()`; plugging the card runs it too. Until this date `onReset()` zeroed
all 28 KB, so every reset was a cold start. Still [F]: whether the ASIC can
itself pull `~{LRESET}` (a host-side card reset), whether it holds the SCC's
/RD and /WR low together during it (the SCC reset is kept as a stand-in; the
firmware issues WR9 = `$C0` on both paths at `$F0A7`), and the TL7705's
1.3 ms release delay ([B] TI SLVS028K), not modelled.

Pinned by `workstation_card_smoke`: cold reset enters `$C000` in the high ROM
half, the card's 65C02 completes the POST, the SCC ends in SDLC at 230400
bit/s, **the card acquires a LocalTalk node address and transmits LLAP
frames**, the bank trampoline is where the map says, `$Cn00` round-trips to
card RAM both ways, `$C800` serves the host driver, the snapshot round-trips
(chip included) and rejects foreign blobs, **a bus reset keeps card RAM and
takes the firmware's warm path (`$C103`) with `$084E`/`$0AE4` intact, a power
cycle clears it and takes the cold one (`$C106`)**, both re-pass the POST,
and — plugged into a real `SlotBus` — the guest reads the shared page through
`Memory::memRead`.

And pinned from outside POM2 entirely by `workstation_card_cardcat`, which
boots **CardCat** off `disks_3.5/CardCat 1.94.po` on an enhanced //e and reads
the answer off the text screen:

```
 4   Apple II Workstation Card
```

CardCat walks the slots looking at each one's firmware signature bytes, so if
the `$Cn00` window served the wrong page — or served ROM where the card serves
RAM — it would say "Unknown" or "No Firmware Card Detected". The test carries
a **negative control**: the same boot with the slot empty must not print the
name, so the string has to be coming off POM2's bus rather than out of
CardCat's own text. Two 40 M-instruction boots, hence the `slow` label.

#### Foreign bus (`Memory::ForeignBus`)

POM2 has exactly one 6502 core and `M6502` reaches memory through `Memory`.
A coprocessor card needs that core over a completely different map. Giving
`M6502` a bus abstraction was measured out of the question before it was
attempted: PERFORMANCE §§ 8.2/8.5 put a branch on the bus path at **+13-16 %**
and *merely testing a flag* at **+7.2 %**.

So nothing was added. `flatBus_` **replaces** the `testMode` test that both
slow paths and `memWrite`'s fast path already made — one byte load for
another — and `foreignBus_` folds into the three derived read gates exactly
the way `readDivert_` does, so `memRead` is untouched. A Memory with a foreign
bus takes the slow path for everything, which costs nothing because nothing
else in POM2 shares that instance. Measured on both `pom2_bench` workloads,
interleaved best-of-5, two passes each: −1.2 % to −2.3 %, with RAM and
framebuffer hashes byte-identical. The honest reading is **no measurable
cost**; the sub-2 % is layout luck, not a speedup.

One thing the setter does beyond the flags: it parks `vblNextEventCycle_` at
the end of time, so a card's Memory never runs the Apple II's beam-race
bookkeeping on every instruction of a machine that has no beam.

### Zilog Z8530 SCC (`Scc8530Device`)

Port of MAME `src/devices/machine/z80scc.{h,cpp}`. **Upstream state, as of
2026-11-01** — a pin is only useful while it describes the code, and this one
had drifted by two months before the parity audit caught it
(`docs/audits/parite-z80scc-2026-11-01.md`):

| Upstream | Date | Taken here? |
|---|---|---|
| `588eeb33` (the original pin) → `19d729b6` | 2026-08-29 → 10-11 | **Yes**, in full. `19d729b6` is receive-overrun reporting and special receive conditions. |
| `2071f9aa` | 2026-10-12 | **Yes.** Rx-Int-on-First-Character arms on mode selection (`doWr1`). |
| `17842be9` | 2026-10-12 | **Partly.** The WR5 fix is taken (a change confined to RTS / DTR / Send Break does not reset the transmitter, `doWr5`). **Not taken**: the per-slot receive-error FIFO that reports parity and framing errors with the character they belong to, and break/abort detection in `write_rx`. |
| `c80d0854` | 2026-10-14 | **Mostly.** Auto Enables now *gates* the transmitter and receiver (`receiveAllowed` / `transmitAllowed` / `resumeTransmit`) instead of rewriting WR3 D0 / WR5 D3 from the pins. **Not taken**: RR2B reporting no pending interrupt as a channel-B special receive condition. |
| `ee22203c` | 2026-10-07 | **Yes** (the loopback half, taken late). In Local Loopback the external RxD pin is ignored; Auto Echo is the exception. |

**Two deliberate divergences, upward.** *Transmit word length* (2026-11-06):
[B] Zilog Z8030/Z8530 SCC Technical Manual 00-2057-03 (1986) § 7.1.6,
Table 7-3 — transmit bits/character are WR5 D6-D5, independent of WR3's
receive length, and "in the Six or Seven Bits/Character modes, unused data
bits are ignored". MAME's `update_serial` (`z80scc.cpp:2849` @ `mame0287`)
builds one diserial frame from the RECEIVE length for both directions; POM2
followed it until `docs/audits/provenance-P1a-guess-arbitrary-2026-11-06.md`
caught it (Rx 8 / Tx 7 sent `$C1` in 10 bit times instead of `$41` in 9).
`txWordLength` now sizes the transmit frame and masks the async byte.
`AMONT FAUX`, pinned by `scc8530_smoke`. *WR14 reset*: the WR14 **hardware**-reset value is
`0x20` here, not MAME's `0x30`: [B] the Am8530H/Am85C30 Technical Manual
(AMD, 1992), Table 7-3 and Figure 2-4, clears WR14 bits 4-0 on a hardware
reset, and bit 4 is Local Loopback. MAME sets it, which would leave a freshly
reset chip deaf to its own RxD pin — and MAME contradicts itself, since its
*channel* reset clears the same bit. `AMONT FAUX`, pinned by
`scc8530_smoke`.

Anything upstream after `c80d0854` is unexamined. When you take another
upstream fix, add its row — a pin that lists what it does **not** include is
worth more than a bare commit hash, which only says where someone once
looked. The 8530 is the
two-channel USART behind the Macintosh and IIgs serial ports and behind the
**Apple II Workstation Card**, which is why it landed: the card's firmware
drives it at `$7500-$7503` in the card's own address space. **Two SDLC
seams a LocalTalk frame crosses** *(2026-09-09, bug hunt #17)*: WR0 Send
Abort also empties the one-byte transmit buffer (on a 1-slot FIFO
`dataWrite`'s `full` test *is* `!TBE`, so a stale byte would open the
retransmission), and `receiveFrame` never pushes past the FIFO's capacity
(a 3-slot FIFO signals full one slot early, MAME `receive_data`,
`wp+1 == rp`): `Channel::rxPending` holds the tail and `pumpRxPending()`
feeds it as the reader drains, putting EOF and the FCS verdict on the byte
that really closes the frame; SCC snapshot v3, fields appended after the
variable-length tx frame. Pinned by `scc8530_sdlc_recovery`. Cleared
verbatim against MAME: the BRG zero-count gating, `update_extint`'s latch
advance, `data_write`'s TBE/`tx_int_disarm` order, the WR0 pointer
protocol, RR3 A-only, RR2 status modification, the baud rate (WR12/13 = 6
→ exactly 230 400), the foreign-bus dummy accesses (a no-op on the CMOS
core), and the card CPU across a host reset.
([printer plan 2 § 5.1](docs/printer_plan_2.md#51-the-341-0358-a-dump)).

**Variant fold.** MAME's `z80scc_device` covers eight parts behind an
`m_variant` bitmask. POM2 instantiates exactly one, the NMOS `TYPE_SCC8530`,
and folds the mask away: no Z-Bus accessors (`SET_Z80X30`), no extended read
or WR7' (`SET_ESCC`/`85C30`), 3-byte receive FIFO and **one-slot** transmit
buffer. Every folded branch is marked at its site, so re-widening the port to
the ESCC is a matter of un-folding, not of re-deriving.

One consequence is worth knowing before debugging against the datasheet:
after the fold, `scc_register_read`'s NMOS remap is unconditional, so RR4-RR7,
RR9 and RR11 are permanently images of RR0/RR1/RR2/RR3, RR13 and RR15. There
are no handlers for them because they are unreachable, not because they were
skipped.

**Two pin orderings, both exposed.** `readAbDc`/`writeAbDc` (A1 = A//B,
A0 = D//C) and `readDcAb`/`writeDcAb` (the other way round), matching MAME's
`ab_dc_*` and `dc_ab_*`. The Workstation Card wires the first: `$7500` is
channel B control, `$7502` channel A control, `$7503` channel A data. That is
how the ROM dump identified itself — `LDA #$03 / STA $7502 / LDA $7502` is a
poll of **RR3**, the interrupt-pending register, which exists in channel A
only, and `$10`/`$30` written to `$7500` are Reset External/Status and Error
Reset.

**Where the abstraction level changes.** The register file, the interrupt
block and the status bits are LLE, verbatim. The wire is **byte-granular**:
MAME shifts individual bits through `device_serial_interface`, POM2 holds a
byte in the shift register for exactly the frame time the same programming
would take (`frameHalfBits` reproduces the `set_data_frame(1, data, parity,
stop)` call, in half-bit units so 1.5 stop bits lands on a boundary) and hands
it over whole at the end. Nothing on an Apple II can observe the difference,
and the seam is where a host-side LocalTalk endpoint wants to attach anyway.
→ [docs/lle_vs_hle.md](docs/lle_vs_hle.md)

**`tick()` counts PCLK, not CPU cycles.** Every rate in the chip descends
from PCLK, so making the caller scale is the only way to keep the BRG
arithmetic identical to the datasheet's `TC = clock / (2 × rate × mode) − 2`.
Both internal clocks run on an exact integer accumulator — `acc += ticks ×
rate`, then whole periods drawn out of it — so a caller that ticks once per
4096-cycle chunk loses no edges and accumulates no drift against one that
ticks every cycle. The Zero Count timer draws them with a modulo and raises
once: it can be programmed faster than the caller's tick granularity (time
constant 0 is PCLK/2), and since its interrupt is a level in RR3 rather than
a counter, N raises and one raise are indistinguishable.

**SDLC is the one part that is NOT a MAME port.** MAME does not model it —
`do_sccreg_wr4` logs *"SDLC - not implemented"* and every CRC reset code in
WR0 is a no-op there — so POM2 models it from the Zilog SCC/ESCC user manual
(UM010902) instead: a [B] primary document where MAME, a [D], has nothing.
Every site is marked `SDLC (datasheet, not MAME)` so the boundary between
the MAME port and the datasheet model stays visible while reading.

What is modelled is what a byte seam can carry: frame delimitation, the Tx
Underrun/EOM latch that closes a frame, Sync/Hunt and Enter Hunt, address
search against WR6 with the `$FF` broadcast, Send Abort, End Of Frame with its
residue code as a special receive condition (so the FIFO locks until Error
Reset), and the CRC as a *guarantee* rather than two bytes on a wire —
`receiveFrame` takes a `crcError` flag for a caller that wants to present a
bad FCS. What is not modelled is what only exists *between* the bytes: bit
stuffing, the flag patterns, and the FM0/DPLL line coding. No register can see
any of it.

One number is worth knowing because it is easy to inherit wrong: **an SDLC
byte is exactly its data bits.** MAME's `update_serial` always hands diserial
a start bit, which is harmless there because MAME does not do SDLC at all;
carrying that over would have made every byte 9/8 too long and put a
230.4 kbit/s LocalTalk driver 12 % off. `frameHalfBits` special-cases it.

**It works, and the proof is not a unit test.** With SDLC in place, the
Workstation Card's own firmware — Apple's LAP driver, on the card's 65C02 —
starts putting real LocalTalk frames on the wire: `0B 0B 81` is **lapENQ**,
LLAP node-address acquisition, and once the node has claimed `$0B` it
broadcasts `FF 0B 84` and short DDP datagrams `FF 0B 01 00 06 …`. The chip's
address filter follows: WR6 ends up holding `$0B`. `workstation_card_smoke`
pins that.

Two things learned by watching it that are worth not rediscovering:

* **The card disables its receiver while it transmits** — LocalTalk is
  half-duplex — and re-enables it afterwards. A host-side endpoint that
  answers a frame must wait for WR3 D0 to come back, not just for an
  inter-frame gap; a reply 100 cycles after the frame closes is dropped
  because `receiveFrame` correctly finds the receiver off.
* **Answering lapENQ with lapACK does not (yet) move the card off `$0B`.**
  The frame is accepted — the FIFO fills and the interrupt fires — but the
  driver keeps enquiring. Whether that is a timing window, a missing status
  bit, or simply what this firmware does with no real network is open.
  → `docs/backlog/cards.md` § CARDS-002

**The Ext/Status latch must be refreshed, not only released** *(2026-09-07)*.
`updateExtInt` (`Scc8530Device.cpp:443-471`, MAME
`z80scc_device::update_extint`, `z80scc.cpp:793`) keeps upstream's `else`
branch (`z80scc.cpp:1189-1197`, *"Update latched value to match current
status"*): without it, once a second source moves while the first is
pending, the latch and the live status never agree again and the
Workstation ROM's ISR at `$EE13` loops for ever. Pinned in `scc8530_smoke`.

**MAME master's interrupt-block fixes, carried forward** *(2026-09-29)*.
The port was then pinned at 588eeb33 (the table above is the current pin);
upstream had since fixed six things POM2 took from master (`z80scc.cpp`, lines cited in the source): a WR9
channel reset clears only *that* channel's IP/IUS and RR3 bits
(`reset_interrupts(int index)` — the pin wiped both channels on "Channel A
Reset" and none on "Channel B Reset"); turning a source off in WR1 withdraws
its IP (`reset_ip`), with a held Ext/Status latch or a waiting character
re-raised when the enable returns; MIE gates `/INT` and the acknowledge but
**not** the IP bits, so RR3 polling with MIE clear works as Zilog documents
and clearing MIE drops a live `/INT`; the BRG Zero Count needs WR1 D0; the
Special Receive Condition interrupt needs a non-zero WR1 Rx mode (the FIFO
still locks); and the receive ring is `3 + 1` slots, so the chip's three
characters fit (the pin overran on the third). Snapshot v4 carries the
4-slot ring; a v3 blob restores with its ring re-laid in read order.

**Receive overrun follows the chip, no longer the old pin.** The pinned
MAME wrote the offending byte into the parked sentinel slot, so RR1 D5 never
surfaced through a data read. POM2 now does what Zilog documents and MAME
master (`19d729b6`) does: the overrunning character overwrites the **newest**
FIFO entry, which carries the Overrun flag — *"only the character that has
been written over is flagged"* (RR1 D5). `scc8530_smoke`
(`testReceiveFifoOverrun`) pins it.

Pinned by `tests/scc8530_smoke_test.cpp` (`scc8530_smoke`): reset values, the
two-step register pointer including Point High, the card firmware's RR3 poll,
BRG arithmetic (TC 10 → 9600 baud at 3.6864 MHz ×16), byte-time-accurate
local loopback, the receive FIFO, vector modification + IUS + the MIE gate,
Zero Count, both pin orderings, and the WR9 reset commands.

**And pinned against real firmware**, which is the stronger of the two.
`scc8530_workstation_firmware` runs Apple's 341-0358-A ROM — the Workstation
Card's own 65C02 image — until it finishes its power-on self-test and
configures the chip. The POST is not a register poke: it is a **255-byte
loopback ping-pong on both channels inside a fixed 8000-poll budget**, so it
fails unless the transmit timing, the TBE/RxCA status bits and the one-slot
transmit buffer all behave together. It passes, and the firmware goes on to
leave the chip in SDLC at **230400 bit/s** — LocalTalk, configured by Apple's
driver against POM2's chip.

Two facts about the card fell out of that test rather than out of reading the
dump, and they are why it is worth its weight: the POST's fixed budget puts a
**ceiling** on the card CPU relative to the chip clock (it passes up to 2.0 MHz
against a 3.6864 MHz SCC and fails from 2.05 MHz — an upper bound, not a
measurement of the real rate), and `3686400 / (6 + 2) / 2 = 230400` with the
firmware's own divisor is what identifies the crystal exactly. The harness borrows `Memory` in
flat test mode and shims the I/O page by decoding effective addresses around
each step — deliberately not a card emulation, and documented as disposable in
the test's header. → [printer plan 2 § 5.2](docs/printer_plan_2.md#52-the-memory-map-the-dump-implies)

**Two receive-side rules** *(2026-09-08, bug hunt #8)*. A character landing
in a FIFO slot clears CRC along with OVERRUN in that slot's error byte
(MAME rewrites framing/parity per byte in `rcv_complete`), so one bad-FCS
frame cannot taint later clean bytes. `restoreSnapshot` budgets per
channel, including the variable-length SDLC `txFrame`, so a truncated
`.p2s` cannot over-read (reachable through
`WorkstationCard::loadSnapshotState`). Both pinned in `scc8530_smoke`, the
second against a `PROT_NONE` guard page so the over-read is a crash on
every POSIX runner.


### FujiNet (SP-over-SLIP relay)

**The built-in `N:` is inside the loopback perimeter** *(2026-09-08, bug
hunt #6)*. `FujiNetNetDevice::destinationAllowed` applies the W5100's
policy on the RESOLVED address (so `localhost`, `127.1` and a hostname
pointing at 127/8 are all caught), under the same `uthernet_allow_loopback`
opt-in (`makeFujiNetCard` takes it) — otherwise `N:HTTP://127.0.0.1:6503/…`
reaches POM2's own AI control server. `parseSpec` refuses control bytes and
spaces, since the devicespec is spliced into the request line and the
`Host:` header. Pinned in `fujinet_net_device`.

[FujiNet](https://fujinet.online/) is an ESP32 peripheral whose headline
feature is the **`N:` network device**: a deported TCP/IP stack the guest
drives with simple commands, so an Apple II gets HTTP(S), TNFS, FTP, SSH,
Telnet and a JSON parser without running a byte of TCP/IP itself. On the Apple
II **every** FujiNet function is a SmartPort unit — block storage, `N:`, the
clock, the printer, the modem, CP/M — which is why POM2 relays *one* protocol
and gets all of them, rather than porting six devices.

`FujiNetCard` combines a relay with an optional local service. It presents a SmartPort
controller to the guest and relays device calls to a real FujiNet, except
for the optional built-in `N:` service. Controller device-count status is
also answered locally. Desktop settings enable the local `N:` by default;
it implements plain HTTP, while disks, CONFIG and clock services remain
peer-backed. See the implementation details below for the network seam.

**Sources.** MAME has no FujiNet device, so there is no [D] MAME port to
follow here (`FujiNetCard.h` says so). The references are the FujiNet wiki
page *"Apple II SP over SLIP"* (revision of 2025-01-25, normative for framing
and the request/response tables), the FujiNet fork of AppleWin
(`source/SmartPortOverSlip.cpp`, `source/devrelay/**`,
`firmware/SPoverSLIP/spoverslip.s` — GPL-2.0-**or-later**, so GPLv3-compatible;
consulted, not copied), and the Apple IIc Technical Reference ch. 6 / IIgs
Firmware Reference ch. 7 for the call convention the spec supplements.

**Four layers, four concerns.**

| File | Concern |
|---|---|
| `SlipFramer.h` | SLIP encode/decode. No I/O, no threads, no protocol. |
| `SpTransport.h` + `SpTcpTransport.cpp` / `SpSerialTransport.cpp` | Byte pipe. TCP (POM2 listens on `127.0.0.1:1985`, a FujiNet *desktop build* connects in) or USB CDC-ACM (POM2 opens a serial device, a *physical board* answers). |
| `SpOverSlipLink.*` | Session: sequence numbers, the bounded round trip, device enumeration, the peer-watching worker. |
| `FujiNetCard.*` | `SlotPeripheral`: synthetic slot ROM, the `$C0n2` trap, RAM/register marshalling. |

**The trap.** The synthesised slot ROM does almost nothing — both entry points
funnel into the same four-instruction tail: `LDA #$65` (or `#$66` for ProDOS) /
`STA $C0n2` / `CMP #$01` / `RTS` (a `SEC`/`BCS` preamble picks the magic byte). `deviceSelectWrite` sees that store and does everything on
the host: decode the parameter list out of emulated RAM, **rewrite the return
address on the stack** past the three inline bytes a SmartPort call carries, do
the round trip, write the response back into RAM, set A/X/Y. The trailing
`CMP #$01` turns the status byte into the carry flag both conventions expect.

**Two things that will bite anyone touching this code:**

- **The stack index must wrap inside page 1.** The AppleWin fork's `regs.sp` is
  already a full `$01xx` address, so it indexes `mem[regs.sp + 1]`. POM2's
  `getStackPointer()` is the 8-bit register, so `0x0100 + ((sp + 1) & 0xFF)` is
  mandatory. Written without the mask, a call made with SP near the bottom of
  the page writes the fixed-up address to `$0200` — corrupting unrelated memory
  and leaving the stale address on the stack. Pinned with `SP = $01`.
- **A buffer inside `$C0xx` is refused.** Marshalling goes through
  `Memory::memRead/memWrite` (mandatory: only the real dispatcher knows whether
  a ProDOS buffer currently resolves to main or aux RAM), and "reading memory"
  in the I/O page toggles soft switches. A malformed parameter list would
  otherwise flip video mode or bank state as a side effect.

**Boot.** The card's ROM reads block 0 of unit 1 to `$0800` and runs it. When
no FujiNet answers it **continues the autostart slot scan** (`JMP $FABA`)
instead of erroring — without that, a FujiNet card in slot 7 would break
booting from the Disk II in slot 6 whenever the FujiNet is not running. Slot 7
is the CLI's preferred slot precisely because the //e scans it first, so a
machine with a FujiNet attached boots straight into its CONFIG — but on a fresh
install slot 7 holds Le Chat Mauve, and `--fujinet` then falls back to the
first free slot (`--fujinet-slot N` to choose).

**Enumeration** is the SmartPort daisy-chain sweep: INIT unit 1, 2, … until one
answers non-zero. *Deliberate divergence from the reference:* the AppleWin fork
registers a device even on the iteration whose INIT failed (it inserts before
testing its own `still_scanning` flag), so its count runs one high; POM2
registers only units that answered `$00`. `sp_over_slip_link_test` keeps that
from being "fixed" back into a bug.

**Threading.** `transact()` blocks the CPU thread under `stateMutex` — the
emulated 6502 is parked inside its `JSR` for the whole round trip, so this is
what the hardware does too, and the alternative (a completion register the ROM
polls) would change the guest-visible protocol and break "any FujiNet software
works unmodified". Local calls default to **250 ms**, configurable in the
FujiNet panel from 50 to 5000 ms. Selected remote host/directory operations
and block I/O for mounted images receive at least **5 s**, subject to any
explicit outer call-budget cap. One deadline covers both send and receive.
A stalled call can therefore hold `stateMutex` for its whole budget; the
longer network policy does not resolve UI responsiveness. Peer acquisition
and enumeration live on the worker thread.

`SpOverSlipLink` has **two** peer-teardown entry points on purpose —
`peerLostLocked()` for callers already holding `callMtx_` (that is `transact()`
itself) and `handlePeerLost()` for everyone else. `std::mutex` is not
recursive, and taking it twice there deadlocks the CPU thread with the 6502
parked mid-SmartPort-call.

**The status readers need a lock of their own** *(2026-09-07)*.
`isConnected()`, `describe()` and `lastError()` read `transport_` and are
called from the CPU worker (`FujiNetCard`'s `$C0xx` path) and the UI, while
`stop()` destroys that transport — a use-after-free, not a stale read. They
could not simply take `callMtx_`: that is held for the whole SmartPort round
trip, so the UI would park behind a silent peer just to paint a status dot.
A second mutex, `transportMtx_` (`SpOverSlipLink.h:260`), guards the pointer
alone, with the order stated where it is declared and at both acquisition
sites: **`callMtx_` → `transportMtx_`, never the reverse.** `transact()`'s
write and read share ONE budget (`setWriteDeadlineMs`,
`SpTcpTransport.cpp:232`), taken *before* `writeAll()` (bug hunt #14,
CHANGELOG 2026-09-09) — otherwise a wedged peer holds `stateMutex` for the
sum of the two. `FujiNetCard`'s `STATUS` has a ceiling like every sibling
command (`READ_BLOCK` exactly 512, `READ` clamped to the guest's count): a
STATUS list has no count in its parameter list, so a reply over 512 bytes
is an I/O error rather than a write over guest RAM.

**The SP listener authenticates nobody, and that is recorded rather than
fixed.** The first process to connect to `127.0.0.1:1985` *is* the SmartPort
device — there is no handshake in the protocol to add one to, and inventing
one would break "any FujiNet software works unmodified", since the wire is
fujinet-pc's. What the code does instead is state the exposure at the
listener: it is loopback-only, it is armed only while the card is plugged,
and the arming, the logging and the INIT-grace drop are documented in place.

**Reset and rewind.** `onReset()` bumps the sequence number (so a response in
flight for the pre-reset request cannot be mistaken for the next answer) and
sends `Control` code `$00` to each device, which is what the spec asks the
Apple II side to do so a modem drops its connection and a printer ejects a
partial page. **Rewind is the honest limitation**: the peer is a live external
device, so rewinding past a `WriteBlock` does not un-write its SD card and
rewinding past an HTTP POST does not un-post it. The ring keeps working; the
card simply does not roll back with it, and `loadSnapshotState` only
resynchronises the link — deliberately *not* `notifyGuestReset()`, because the
user rewound, the machine did not reset, and hanging up somebody's modem
because they scrubbed the timeline would be wrong.

**Not supported: //c-class.** Their forced INTCXROM masks all slot ROM. On a
real //c the FujiNet *is* the SmartPort on the disk port, so the correct
integration is to hang the relay off the on-board `$C500` hole — separate work.

**Printer tap.** Bytes the guest WRITEs to the peer's printer unit are also
spooled to POM2's `ImageWriter`, through the same
`bytesWritten()`/`drainSpoolFrom()` contract `PrinterCard` and `GrapplerCard`
use, so `pumpImageWriter`'s shared `printerFeedCursor` handover rules apply
unchanged. Ranked between the parallel cards (which outrank it) and the SSC tap
(which it outranks). The peer still prints its own copy — this is a tap.

The unit is identified by its DIB **name**, not its type byte: the firmware's
`iwmPrinter::create_dib_reply_packet` (lib/device/iwm/printer.cpp:32) sets
`dib.type = SP_TYPE_BYTE_FUJINET_MODEM`, so **the printer advertises itself as
a modem**. That is an upstream copy-paste bug; the name ("PRINTER") is right.
The correct type byte ($14) is accepted too, so this survives an upstream fix,
and `fujinet_card_smoke_test` reproduces the bug so the workaround cannot be
tidied away by someone who has not met it.

**Helper process.** POM2 can launch a FujiNet desktop build itself
(`ChildProcess`, `FujiNetCard::startHelper`) rather than making the user start
one by hand, and terminates its whole **process group** on exit — killing only
the direct child leaves grandchildren holding the loopback port, which is what
would make the *next* POM2 session fail to bind 1985. POM2 does not touch the
helper's `fnconfig.ini` (WiFi credentials live there, and the firmware's Apple
default for Bus-over-IP is already 127.0.0.1:1985). Desktop packages now
include SHA-256-pinned upstream FujiNet-PC Apple v1.5.2 binaries where upstream
publishes them (macOS arm64/x64, Windows x64, Linux x64). POM2 copies the
selected runtime to per-user data before starting it, preserving writable
configuration and SD storage. Vendoring the firmware source into POM2's build
was considered and rejected — see docs/fujinet_plan.md § 8.

**Driving it against a real peer — what bites** (measured 2026-08-21, against
the `fujinet-go-apple2-desktop` firmware serving a TNFS-hosted image):

- **Historical timeout finding, now addressed in the policy/UI.** The
  2026-08-21 TNFS run exceeded the then-uniform 250 ms response budget;
  setting `fujinet_timeout_ms_slot<N>` to 3000 was the recorded workaround.
  Current `SpOverSlipLink::transact` gives selected remote calls and
  mounted-image block I/O at least 5 s, while the panel exposes the local-call
  budget (50–5000 ms). A delayed directory fake-peer regression covers the
  distinction. Revalidate the actual peer/TNFS image before claiming the old
  boot observation is resolved end to end; see NETWORK-004 in the backlog.
- **`FN ERROR` is OUR message, not BASIC's.** The card ROM prints it at
  `$Cn42` when the boot read fails (`buildRom`, text stored reversed at
  `$CnF0`). Seeing it means the `JSR $Cn60` came back with carry set — no
  peer, or a read that failed — *not* that the guest mistyped `PR#n`.
- **A network-backed SmartPort call freezes the whole emulator.** `transact()`
  runs on the CPU thread inside the call, under `stateMutex` (deliberate — see
  the threading note in `SpOverSlipLink.h`). While a read is in flight neither
  the UI nor the AI control server can take the lock, so POM2 looks hung for
  the duration. At the 250 ms default that is invisible; at 3000 ms over a real
  network it very much is not.
- **Attach the peer BEFORE booting from the card.** The //e autostart scans
  slot 7 at power-on; with no peer yet the card correctly steps aside and lets
  the scan carry on to slot 6, but a later `PR#7` then prints `FN ERROR`
  instead of booting. The order that works: reset to the BASIC prompt, attach
  the FujiNet, *then* `PR#7`.
- **The desktop peer is a shared library, not a daemon.** The "FujiNet Go
  Apple II" bundle ships `libfujinet.dylib` plus a runtime tree
  (`fnconfig.ini` + `SD/` + `data/`); the entry point is
  `fujinet_desktop_start_runtime(root, config, sd, data, port)` (non-zero =
  started), with `fujinet_desktop_stop_runtime()` to match. Its stock
  `fnconfig.ini` already carries `[BOIP] host=127.0.0.1 port=1985`, which is
  exactly what this card listens on. Do NOT poll
  `fujinet_desktop_copy_recent_log()` on a timer to tail its log — doing so
  killed the runtime a few seconds after every start, right after it answered
  the device enumeration.
- **Three POM2 bugs used to stand between the guest and the FujiNet.** All
  fixed 2026-08-21; recorded because each was invisible from the guest side
  and looked like a broken peer.
  - **`CONTROL` went out without the control list's 2-byte length prefix.**
    The peer skips exactly `11+2` bytes before reading the list, so a list
    shorter than two bytes ran its iterator past the end of the packet: it
    threw `std::length_error`, did not catch it, and **aborted the whole
    FujiNet process**. That was every "the firmware keeps dying" symptom in
    this subsystem. A longer list did not crash it but lost its first two
    bytes to the length field, which is why CONFIG showed empty host and
    drive slots while the peer's web UI showed them populated. Fixed in
    `SpOverSlipLink::control`, pinned by `sp_over_slip_link`.
  - **The DIB name arrives malformed from upstream.** `disk.cpp:106` builds
    it as `"FUJINET_DISK_" + std::to_string(disk_num)` where `disk_num` is a
    `char` holding an ASCII digit, so `std::to_string` promotes it to int and
    the device that means to be `FUJINET_DISK_0` calls itself
    **`FUJINET_DISK_48`**. Guest software looks for the exact name, so NETCAT
    printed "FUJINET_DISK_0 NOT FOUND" and stopped. Repaired in the relayed
    status (`repairDibName`), narrowly enough that it evaporates when
    upstream fixes the `to_string`.
  - **`kMaxUnits` was 8, and 8 is not a FujiNet.** Its SmartPort chain is the
    disk slots FOLLOWED BY the Fuji control device, `NETWORK`, the clock, the
    printer and CP/M. The sweep stopped after the disks, and because the
    guest's "how many devices?" is answered locally from that count the guest
    never probed further either — so every non-disk function was invisible.
    Raised to 32; the sweep still stops at the first unit that does not
    answer, so a short chain costs nothing.
  Verified end to end afterwards: NETCAT reports `NET DEV IS 11` and reaches
  `CONNECTED to N:HTTP://THEOLDNET.COM/`, and the panel lists all 13 devices.
- **`POM2_TRACE_FUJINET=1` traces every call, and peer death is now loud.**
  Three moving parts in two processes means the only question that matters
  when something breaks is which one went quiet, and a peer dying used to
  slip past as one INFO line among hundreds. The loss is now a WARNING
  carrying the session's lifetime and how much it served —
  `peer LOST after 22 s — 40 call(s) served, 0 timeout(s)` — because a peer
  that dies after two calls is a different bug from one that dies after ten
  thousand. That line plus the per-call trace localised the printer-unit
  crash below in a single run.
- **POM2's own guest-reset broadcast was killing the peer.**
  `notifyGuestReset()` sends Control $00 to ordinary devices — the courtesy the
  spec asks for, so a modem drops its line and a printer ejects its page. The
  printer unit ABORTS on it (below), and POM2 sends that broadcast on EVERY
  guest reset, so every Ctrl-Reset and every boot killed the FujiNet a moment
  later. The guest then reported whatever it was doing when the corpse
  stopped answering — "connection error", "FujiNet not found", a browser that
  loads and then cannot fetch — and none of those point at a reset that
  happened seconds earlier. The printer is now skipped in the broadcast, and
  a guest-issued reset to it is answered locally: `isPrinter()` matches on the
  DIB name, so a fixed firmware needs no change here. FujiNet's own control
  unit is skipped too: its CONTROL $00 means REBOOT, which disconnects the
  CONFIG boot disk during an Apple II reset.
- **A `CONTROL` to the peer's PRINTER unit kills it** (upstream). The packet
  is byte-identical in shape to the ones the neighbouring units answer
  normally, yet the peer aborts out of `Request::from_packet`. Same unit
  whose DIB already carries the modem's type byte. Nothing to fix here — but
  expect it, and expect the trace to name it.
- **POM2 serves `N:` ITSELF now** (`FujiNetNetDevice`, on by default;
  `fujinet_builtin_network<slot> = false` turns it off). The peer's own `N:`
  is inert on the desktop build (below), so relaying faithfully to it means
  the guest can never fetch anything — this is the difference between a
  machine that browses and one that does not. Disks, CONFIG and the clock
  still go to the peer.
  It is a real device to the guest, not a shim over one: it answers the DIB
  as "NETWORK" and is counted in the unit-0 device count, so a guest finds it
  **even with no peer attached at all** — which matters, because the peer
  dies easily and the device list is cleared when it does.

  **Where it sits in the chain is not a free choice.** A SmartPort chain is
  contiguous `1..N` — what unit 0 answers is a COUNT, not a highest-unit
  number — and every standard chain walk, including POM2's own
  (`SpOverSlipLink::enumerateDevices`), stops at the first unit that answers
  "no device". Parking the device at a fixed unit 11 therefore made it
  invisible to the very scan meant to find it: with no peer the guest probed
  unit 1, got nothing, and never looked further. So: the peer's NETWORK unit
  when it has one (overridden in place), otherwise the slot just past its
  last device. Three rules follow, each of which was a live bug —
  · never answer for a unit the peer really holds (a remembered unit plus a
  peer that came back with a different chain = ProDOS reporting an I/O error
  on a good volume);
  · never claim a unit while a CONNECTED peer is still enumerating — its list
  is empty for the whole sweep and it is about to publish;
  · hold the unit steady while the guest has a session open, so a peer dying
  mid-fetch does not move the device under its feet.
  Two things cost debugging time and are worth knowing. The devicespec is NOT
  the whole control list: the guest sends aux1 (open mode), aux2
  (translation), THEN the spec — `04 00 4E 3A 68 74 74 70 …` off the wire
  from the FujiNet Contiki browser — and taking the list verbatim put two
  binary bytes in front of every URL. And guest read loops end when STATUS
  stops saying "connected", so that flag has to track "bytes remaining", not
  "socket open". Scope is HTTP over plain TCP, which is what the retro web
  serves; no TLS, no SSH, no JSON.

  **Every wait is bounded, and one deadline covers the whole exchange** — DNS,
  connect, request and body together. This *used* to be the difference between
  a working window and a frozen one: the fetch ran on the CPU thread inside
  `runCpuSlice`, which holds `stateMtx`, so an unbounded fetch was an
  unpaintable window whose own Stop button was out of reach. It runs on its
  own guarded worker now (`FujiNetNetDevice.cpp:424-427`, tag `FujiNetN`), and
  the deadline stayed for the reason that outlives the lock: a fetch that
  cannot end is a socket and a thread that never go away. `cancel` is noticed
  within one `kWaitSliceMs = 100` slice (`FujiNetNetDevice.cpp:181`). Two traps, both
  measured rather than assumed: `SO_SNDTIMEO` does **not** bound `connect()`
  (macOS, 192.0.2.1 — 75 s against an 8 s request), and a per-recv timeout
  never bounds a *transfer*, so a server drip-feeding one byte just inside it
  holds on for ever. `getaddrinfo` is unbounded too and there is no portable
  async resolver, so the lookup runs on its own thread and is abandoned if it
  overruns. Finally, a short read is reported as an ERROR, never as a short
  page: a truncated document the guest cannot distinguish from a whole one is
  the one failure nobody can diagnose from the Apple II side. Pinned by
  `fujinet_net_device`, including a stalled server and a blackholed host.
  Verified: the FujiNet Contiki browser fetches theoldnet.com through it,
  77 169 bytes, with no peer running.
- **The desktop firmware's `N:` device answers "connected" without
  connecting.** The Apple II gets `CONNECTED to N:HTTP://…` and no outbound
  socket is ever opened, watched live on the peer's descriptors. Not the
  relay: the same firmware opens real TCP for TNFS on the same machine. Its
  WiFi is a `DummyWiFiManager`. `N:` wants a real board over USB.
- **Its web admin UI (127.0.0.1:64001) is the reliable way to mount media**,
  far more so than driving the guest-side CONFIG program: `/browse/host/N`
  walks a TNFS host and `?action=newmount&slot=N&mode=r` fills a drive slot.
- **A host-side per-application firewall can look exactly like a relay bug.**
  On a Mac running Little Snitch, every outbound *UDP* datagram from the
  firmware process was dropped while TCP was allowed. TNFS tries TCP first and
  falls back to UDP, so the visible symptom was a 28 s stall and
  "File System error" — with POM2 nowhere in the path. Isolate it by browsing
  from the firmware's own web UI, which never touches the emulator.

**TNFS media** (`TnfsClient.*`, `TnfsMedia.*`) is the other half of the same
world and needs no peer: a positional `tnfs://host[:port]/path/image.po`
fetches the image into a per-user cache and boots it like any local file, and
a cache hit opens no socket, so the second run works offline. Cache keys hash
host + port + path and retain a sanitized readable tail. An unchanged key
reuses a nonempty file without remote size/content validation; a renamed
remote path creates a separate entry. Guest writes affect this cached local
image, not the server. The cache lives beside the settings store in
`tnfs_cache`. `pruneTnfsCache` sweeps by mtime against
`kTnfsCacheBudgetBytes = 512 MiB` after a successful new download, preserving
the just-fetched image. Cache hits refresh mtime but do not run the sweep.
The fetch itself is bounded by `TnfsFetchLimits::deadlineSeconds`, cut from
180 to **60 seconds**: the number is not how long a large image
takes, it is how long a user stares at an unpainted window — the pre-window
fetch runs before any GLFW window exists — before deciding POM2 has hung.
New downloads are capped at 32 MiB. Deadline checks between operations and
64 KiB chunks can be delayed by an in-flight client request; this is not an
exact wall-clock cutoff. `SIGINT` is wired to the fetch's abort flag because
there is no UI yet to press cancel in; a second interrupt restores default
termination. A failed/cancelled download publishes no partial image, logs
the error and lets startup continue without the positional disk.

CLI: `--fujinet[=PORT]`, `--fujinet-serial[=DEVICE]`, `--fujinet-slot N`.
Panel: View ▸ FujiNet. Design notes and the remaining phases:
[docs/fujinet_plan.md](docs/fujinet_plan.md).


**The serial transport's write is bounded** *(2026-09-08, bug hunt #11)*.
`SerialPort::writeAll(p, n, timeoutMs, abort)` takes one deadline for the
whole call and a stop latch it re-reads every 25 ms slice — never a fresh
poll per stall, since it runs on the CPU thread under `stateMutex` — on
Windows too, and `SpSerialTransport` honours `setWriteDeadlineMs` like the
TCP transport. Pinned in `serial_port`.

### Network backends

`NetworkBackend.h` — the host-side transport that carries raw Ethernet
frames for the two Uthernet cards. Shape follows AppleWin's
`source/Tfe/NetworkBackend.h` (GPL2+).

**Who actually needs it.** Only the paths that move *frames*:

| Card | Mode | Needs a backend? |
|---|---|---|
| Uthernet I (CS8900A) | all | **yes** — it is a plain NIC |
| Uthernet II (W5100) | TCP, UDP | **no** — host sockets |
| Uthernet II (W5100) | MACRAW, IPRAW | yes |

That table is the single most important thing about this subsystem: the
Uthernet II is fully functional for IRC / telnet / FTP with **no backend
at all**, because its W5100 is a TCP/IP offload engine, not a NIC — POM2
maps its four sockets straight onto host sockets. Only the Uthernet I
(whose guest software — IP65, Contiki, ADTPro-ethernet — carries its own
stack and hands the card whole frames) is hard-gated on a transport.

**Platform coverage** (2026-08-01). Host sockets — hence Uthernet II
TCP/UDP, the SSC telnet bridge and the AI control server — now work on
**Windows** as well, through `src/SocketCompat.h` (see [§ Host
sockets](#host-sockets-posix--winsock)). The libslirp backend is still
Linux/macOS only, so **Uthernet I has no host transport on Windows**:
vcpkg does carry a libslirp port, but `SlirpNetworkBackend`'s poll loop
is written against POSIX `poll()` over the fds libslirp returns, and that
port cannot be verified without a Windows libslirp build to test against.
CMake therefore does not even look for libslirp on WIN32 — a documented
absence beats a wall of missing-header errors. *(Superseded 2026-11-05: the
built-in NAT below carries the Uthernet I's frames on Windows; the default
`slirp` setting resolves to it where libslirp is absent.)*

Four implementations:

- **`NullNetworkBackend`** — always available, `isValid()` false. Frames
  are dropped, nothing arrives. Keeps the cards pluggable and
  software-detectable on a build with no host networking.
- **`LoopbackNetworkBackend`** — `transmit()` feeds `receive()`. Drives
  both pinned smoke tests (no real network in CI) and is selectable at
  runtime as a self-test mode.
- **`SlirpNetworkBackend`** (`SlirpNetworkBackend.h/.cpp`) — libslirp
  user-mode NAT. **Optional build dep**, gated on `POM2_HAVE_SLIRP`
  which CMake sets when `pkg-config` finds `slirp`.
- **`BuiltinNatBackend`** (`makeBuiltinNatBackend`) — POM2's own user-mode
  NAT over the portable sockets, in every desktop build; see
  [below](#the-built-in-virtual-network-builtinnatbackend).

**Why libslirp and not TAP/pcap.** Both classic ways to bridge Ethernet
need root (`CAP_NET_ADMIN` / `CAP_NET_RAW`). libslirp terminates the
guest's IP inside our process and re-opens ordinary user-space sockets:
no privileges, no host configuration, identical behaviour in CI. The
cost is slirp's documented limits — outbound only (no inbound without
explicit port forwarding), ICMP only where the host allows unprivileged
ping sockets, and the guest is unreachable from the LAN.

Virtual network (libslirp defaults, same as QEMU `-net user`):

```
10.0.2.0/24   the virtual network
10.0.2.2      virtual router / gateway (the host)
10.0.2.3      virtual DNS server
10.0.2.15     what the DHCP server hands out
```

Configure IP65 / Contiki with `10.0.2.15 / 255.255.255.0 / 10.0.2.2 /
10.0.2.3` if you skip DHCP.

`resolveMac()` synthesises `52:55:<ip bytes>`, which is exactly what
libslirp's own ARP responder replies for its virtual network (see
libslirp `src/arp_table.c`), so an IPRAW frame is well-formed without
paying an ARP round-trip the guest never observes.

**Threading.** Backends are driven from the CPU thread under
`stateMutex`, via `SlotPeripheral::advanceCycles`. Nothing may block:
`receive()` returns <= 0 when idle and `poll()` uses a zero timeout.
Both cards throttle to one `poll()` per ~2048 CPU cycles (≈ 500 Hz),
well inside any Ethernet deadline and cheap enough to leave
unconditional in the cycle hook.

Settings key `ethernet_backend`: `slirp` (default) | `builtin` | `loopback` |
`none`. Takes effect on the next plug (profile switch or Slot Config change).
`slirp` means "the NAT": libslirp where the build has it, POM2's built-in
network where it does not (`resolveEthernetBackend`, `BuiltinNatBackend.h`).

#### The built-in virtual network (`BuiltinNatBackend`)

*(2026-11-05.)* libslirp was the only transport that carried frames, and it is
an optional dependency Windows builds do not have — so on Windows the
Uthernet I plugged, probed, and never saw a frame. `BuiltinNatBackend` is a
user-mode NAT over the portable sockets the Uthernet II already uses
(`SocketCompat.h`), compiled into every desktop build. It keeps **libslirp's
numbering** on purpose — 10.0.2.0/24, gateway .2, DNS .3, lease .15 — so one
guest configuration works on either backend. libslirp stays the default where
it exists: it is the more complete stack.

| File | Owns |
|---|---|
| `NatPacket.*` | Ethernet / ARP / IPv4 / IPv6 / ICMP echo / UDP / TCP, checksums, bounded fragment reassembly |
| `NatDhcp.*` | one guest, one fixed lease |
| `NatDns.*` | DNS at 10.0.2.3 and fd00:2::3; asynchronous host lookups and native DNS records |
| `NatUdp.*`, `NatTcp.*` | the two relays |
| `NatHost.h`, `NatHostSockets.cpp` | the host socket seam and its real implementation |
| `BuiltinNatBackend.*` | the gateway (ARP, ping, DHCP), the frame queue, **the fence** |

What it carries: IPv4/IPv6 UDP and TCP, IPv4 DHCP, ping to the virtual
router, DNS records, fragment reassembly and explicit TCP/UDP port forwards.
IPv6 advertises `fd00:2::/64` by SLAAC, with router `fe80::2`, gateway
`fd00:2::2` and DNS `fd00:2::3`. ND validates hop limit and options; RAs are
refreshed every 200 seconds. Reassembly is capped at 32 datagrams per family,
expires after 30 s (IPv4) / 60 s (IPv6), and rejects conflicting IPv4 overlaps
and every IPv6 overlap. Large host UDP replies are fragmented to the 1500-byte
MTU. Other ICMP is not relayed to the Internet.

**Two POM2 computers on the same LAN.** Publish only the guest services that
should be reachable. With POM2 closed, put this in each computer's `state.cfg`
(plain values, no quotation marks), then relaunch or replug the Ethernet card:

```ini
ethernet_backend=builtin
uthernet_nat_forwards=tcp:0.0.0.0:6502:23;udp:0.0.0.0:6502:6502
```

Each rule is `tcp|udp:bind-ip:host-port:guest-port`, separated by semicolons.
Here TCP port 6502 on the computer reaches the guest's telnet port 23; UDP
6502 reaches guest UDP 6502 and preserves host source port 6502 when that
guest service initiates traffic. `0.0.0.0` listens on the LAN interfaces;
use the computer's specific LAN address to select one interface, or
`127.0.0.1` for local access only. No rule means no published port. The list
is capped at 32 and malformed lists are rejected as a whole; binding failures
are logged with the host port. A nonempty list selects the built-in NAT even
when the general choice is `slirp`.

Both guests can retain 10.0.2.15: they are on separate virtual networks. If
the computers are 192.168.1.10 and 192.168.1.11, guest A contacts
**192.168.1.11:6502**, and guest B contacts **192.168.1.10:6502**. Their guest
applications must listen on the guest ports in the rules, and the computers'
firewalls must allow those published ports. This is IP service forwarding;
Ethernet broadcasts and non-IP protocols do not cross between the computers.
It applies to Uthernet I and Uthernet II MACRAW/IPRAW; W5100 TCP/UDP offload
uses its own host sockets and LISTEN controls.

**The fence is one pure function**, `nat::routeDestination`, pinned as a table.
Same decision and same setting (`uthernet_allow_loopback`) as
`W5100Device::checkDestination` and `SlirpOptions::allowHostLoopback`:

- **the gateway is not the host's loopback.** In Casso, whose virtual network
  this design follows, it is (`VirtualSubnet::GuestToHost`: gateway →
  127.0.0.1); that alias was deliberately not taken, because it is the route by
  which a guest reaches POM2's own AI control server. With the opt-in it is the
  loopback, and replies are shown as coming from the gateway.
- 127/8, 0/8, 169.254/16 named directly: refused (the opt-in allows 127/8
  only). 224/4 and 240/4: refused — DHCP's broadcast is intercepted before the
  fence. The rest of 10.0.2.0/24: nobody, refused. `uthernet_slirp_restricted`
  refuses everything but the virtual services.
- the DNS address is DNS over UDP port 53 and nothing else. libslirp re-dials
  that address on the host's resolver keeping the guest's port — 127.0.0.1
  under dnsmasq and several VPN clients (the hole `framesNamesHostLoopback`
  closes). Nothing is re-dialled here, so the hole has no counterpart.

A refused TCP connection is **reset** and opens no host socket; a refused
datagram is dropped.

**DNS A queries use the host resolver** — `W5100Resolver`, including its
cache and hosts-file behaviour. Other IN record types use native wire queries
on capped workers (`res_nsend` on Unix; the system DNS-server list on Windows,
with TCP fallback for truncated UDP answers). This preserves AAAA/MX/TXT/PTR/
SRV data, compression and negative response codes. Queries are validated,
pending requests are capped at eight per virtual DNS server, retries share a
lookup, new wire lookups are limited to four/second, and deadlines are 8 s.
No native resolver call blocks the emulator lock. `W5100Resolver::peek` checks
late A answers without starting another lookup.

**UDP is address-restricted**: a datagram reaches the guest only from an
address that flow has written to (any port of it — TFTP answers from a port it
picks). libslirp forwards whatever arrives. The host socket takes an ephemeral
port; Casso binds the guest's own port number, which would let the guest
choose a port on the host.

**TCP** holds the SYN-ACK until the host connect completes, so "refused"
reaches the guest as a reset rather than as a connection that opens and dies.
No congestion control on the virtual wire. Retransmission backs off from 1 s
to 60 s, with eight retries. Zero-window probes have a separate persist timer,
also backing off to 60 s, which keeps probing without exhausting that retry
budget; opening the window resumes the stream without duplicating its first
byte. Accepted inbound connections initiate a guest-side SYN and wait for its
SYN-ACK before exchanging data. Limits: 32 TCP connections, 32 UDP flows,
512 IPv6 peer/address pairs.

Grades: the protocols are [B] (RFCs 768, 791-793, 826, 894, 1035, 1071, 2131,
2132, cited at each site); the structure is [D] Casso @ 2d899adf (MIT) and the
numbering [D] libslirp. **Not verified: a Windows build** — the code goes
through `SocketCompat.h`, which Windows CI compiles, but nothing here has run
on Winsock yet. A real guest stack HAS been run against it: `a2osx_boot` boots
A2osX on each of its three Ethernet drivers (Uthernet II MACRAW, Uthernet II
IP-offload, Uthernet I) over each transport, and its `libtcpip` takes a DHCP
lease and gets `ping 10.0.2.2` answered through the built-in network. That
covers ARP, DHCP and ICMP with a real guest; the **UDP and TCP relays and the
DNS server have only met the test's own hand-built segments** — settled by an
IP65 or Contiki client fetching something through them. Pinned by `builtin_nat`:
the test is the guest and, through the `NatHost.h` seam, the remote peer, with
its own clock; then real sockets on 127.0.0.1. Five negative controls were run
by hand (gateway aliased, 127/8 allowed, `peek` replaced by `resolve`,
strangers' datagrams accepted, SYN-ACK before the connect): each fails it.

**The virtual router no longer reaches the host's own loopback**
*(2026-09-07 — S2)*. libslirp's `disable_host_loopback` was left at 0, so a
guest carrying its own IP stack could open `10.0.2.2:<port>` and slirp
re-opened it as `127.0.0.1:<port>` on the host — the Uthernet II's SSRF
(§ [Uthernet II](#uthernet-ii-w5100)) by a second route, and the two had to
be closed together or the escape simply moves cards. `SlirpOptions`
(`SlirpNetworkBackend.h:70-95`) carries the two knobs, both defaulting to the
safe answer: `allowHostLoopback` (false → `cfg.disable_host_loopback = 1`)
and `restricted` (false — the guest may still reach the LAN and the
internet). `makeEthernetBackend` (`MainWindow_SlotConfig.cpp:451-484`) reads
them from `uthernet_allow_loopback` and `uthernet_slirp_restricted`; the
first key is shared with `W5100Device::setAllowLoopback`, because it is one
user decision about one perimeter. Nothing else changes: the LAN, the
internet and the virtual DHCP/DNS services at 10.0.2.2-3 keep working.

**`disable_host_loopback` is only half of that fence** *(2026-09-09, bug
hunt #14)*. libslirp's flag refuses the *alias* route (`10.0.2.2`, which
`sotranslate_out` would re-open on loopback); a frame naming `127.0.0.1`
(or `0.0.0.0`) *directly* is an ordinary foreign destination and slirp
dials it. Three raw guest paths land in `transmit()` — the CS8900A's TX
buffer, the W5100's MACRAW and IPRAW — so `SlirpBackend::transmit` drops
any IPv4 frame whose destination is 127/8, 0/8 or 169.254/16 while
`allowHostLoopback` is false, and says so once. Deliberately narrower than
`W5100Device::checkDestination`: 224/4 and 255.255.255.255 must stay, or the
guest's DHCP DISCOVER never reaches slirp's own server. Pinned by
`slirp_loopback_fence` (four cases including the opt-in; exit 77 without
libslirp). The same policy now lives in four places — `W5100Device`,
`FujiNetNetDevice`, the slirp backend and the built-in NAT's
`nat::routeDestination` — a drift risk to keep in mind when one of them
changes; they are not interchangeable (an IPRAW DHCP broadcast
must pass the backend and would fail `checkDestination`).

**libslirp 4.9.6 closed the direct route itself** *(2026-10-25 upstream,
found 2026-11-08)*. Its "Reject martians" fix drops a guest packet naming
127/8 or 0/8 whatever `disable_host_loopback` says, so with the opt-in a
guest reaches the host only through the gateway alias `10.0.2.2` — which is
the route libslirp documents. `slirp_loopback_fence` failed on Homebrew's
4.9.7 because its opt-in case dialled 127.0.0.1 directly; it now checks the
alias (closed by default, open when allowed) and only reports the direct
route. POM2's own drop stays: it is what closes the direct route on an older
library.

**A CS8900A reset clears the decoded multicast hash mask** *(same hunt)*.
The Logical Address Filter at PacketPage `$0150-$0157` is zeroed by the
reset's `std::fill`, but `shouldAccept` tests `hashMask_`, the decoded
copy, which was only rebuilt from a LAF byte write; a driver that resets
and wants no groups never writes the LAF, so the previous driver's groups
stayed live behind a register reading zero — the `recvControl_` defect of
2026-09-07, one member over. `uthernet_cs8900_smoke` gained the case.
The multicast I/G bit, recorded here at the time as `buffer[0] & 0x80` (as
MAME/VICE's `should_accept` reads it), was fixed on 2026-10-18: `shouldAccept`
tests bit 0, where 802.3 and the CS8900A datasheet put it, so a real
multicast MAC goes through `MulticastA` — a [B] over a [D].

### Uthernet I (CS8900A)

`UthernetCard.h/.cpp` (card, catalog key `uthernet`) +
`Cs8900aDevice.h/.cpp` (chip). Port of MAME
`src/devices/bus/a2bus/uthernet.cpp` (BSD-3, R. Belmont) over
`src/devices/machine/cs8900a.cpp` (GPL-2.0+, Rhett Aultman, from Spiro
Trikaliotis' VICE model). POM2 is GPL-3.0, which GPL-2.0+ permits. Every
function in `Cs8900aDevice.cpp` carries the MAME line range it mirrors.

The card is a ~40-line shim, exactly as in MAME: `$C0nX` forwards the low
nibble straight to the chip, and that is the *whole* address decode. There
is no slot ROM — a2RetroSystems left the CS8900A's boot-PROM interface
unpopulated — so `slotRomRead` keeps the SlotPeripheral `$FF` default and
every driver is loaded from disk. Presenting a signature here would make
ProDOS probe a device that does not exist.

**Chip shape.** 16 bytes of I/O space hiding a 4 KB indirect register
file (the *PacketPage*). Set a pointer at `$C0nA/B`, read/write the data
window at `$C0nC/D`; pointer bit 15 enables auto-increment (by **one**,
not two — odd pointers are legal). Frames are not DMA'd: a received frame
lands at PacketPage `$0400` and is read out byte-at-a-time through the
RXTXDATA window at `$C0n0/1`.

**Transmit is a four-step handshake** (`cs8900a.cpp:210-215, 839-904`)
and skipping a step must emit nothing — pinned:

1. write TxCMD (`$0144`) → `GOT_CMD`
2. write TxLength (`$0146`) → `GOT_LEN`, if `3 <= len <= 1518`
3. **read** BusST (`$0138`) and observe `Rdy4TxNOW` → `READ_BUSST`
4. push `len` bytes through RXTXDATA; the last one releases the frame

**Receive is polled.** Reading RxEvent (`$0124`) pops the next accepted
frame into PacketPage and flips to `GOT_FRAME`. Reading RxEvent *again*
before the payload is drained can be an "implied skip" when another frame
is waiting; an empty event leaves the committed `RxStatus` intact. Payload
readback order is the
datasheet's: RxStatus H/L, RxLength H/L, then payload L/H per word.

**The ISQ is synthesised** *(2026-09-07)* from the event registers, so the
driver idiom "read `$C0n8` until it returns 0" sees frames and `TxEvent`
signals `TxOK`. The inbound queue is byte-capped (~4 KB, as on the chip)
and drops the **arriving** frame while counting `RxMISS` + BufEvent; a
reset re-decodes the address filter `RxCTL` drives. The `readRxBuffer`
advance asymmetry is **not** a defect — it is MAME's order ([D]), deliberate
and pinned. `RxCFG.Skip_1` follows the datasheet: [B] CS8900A data sheet
§§ 4.4.6, 5.2.5 — a committed receive-frame discard (since 2026-10-18; it
had been left as MAME parity). The PacketPage frame-buffer window is still
MAME parity, [D] with no higher source read for it. Details that each disarm
the ISQ when wrong (round 3):

- **`RxMISS` is BufEvent bit 10, not bit 9.** `kBufEventRxMiss = 0x0400`
  (`Cs8900aDevice.cpp:92`); bit 9 (`$0200`) is `TxUnderrun`.
- **BufEvent and RxMISS clear on read**, on the way *out* of the access so
  the word the guest is fetching is the one it gets
  (`sideEffectsAfterReadPp`, `Cs8900aDevice.cpp:880-910`) — the "read until
  0" idiom's exit condition.
- **The ISQ latch and a direct `RxEvent` read share one staged frame**
  (`isqStagedFrame_`, `Cs8900aDevice.cpp:763-879`), not two consumers of one
  queue.
- **`TxOK` follows the transmitter, not the backend.** It is gated on
  `txEnabled_` alone (`Cs8900aDevice.cpp:560`) — upstream's condition —
  so a card with no host transport (`ethernet_backend = none`, or a build
  with neither libslirp nor sockets) still completes a transmit.

**Deltas from MAME**, all deliberate:

- MAME is *pushed* frames by `device_network_interface::recv_start_cb`
  (`cs8900a.cpp:1483-1512`). POM2 has no such bus, so `pumpBackend()`
  pulls from the `NetworkBackend` on the cycle hook and applies the same
  `shouldAccept()` pre-filter before queueing (bounded to 32 frames per
  call so a busy link can't stall the CPU thread inside one
  `advanceCycles`).
- MAME's `assert()`-heavy PacketPage macros become clamped accessors: a
  mis-decoded `$C0nX` must never take the emulator down.
- `machine().side_effects_disabled()` has no POM2 analogue; `peek()`
  gives the debug panel the same side-effect-free read.
- The multicast hash filter needs MAME's `util::crc32_creator::simple`;
  `crc32Ieee()` is a local standard IEEE 802.3 CRC-32 (reflected, poly
  `0xEDB88320`), which is the same function.

**Snapshot**: the whole 4 KB PacketPage rides along. That sounds heavy
for a 60 Hz rewind ring until you notice `RewindBuffer.cpp:33-170`
XOR-deltas it — a mostly-idle NIC costs a handful of bytes per frame. The
*inbound frame queue* is deliberately NOT saved: it mirrors host network
state that has moved on by the time a rewind replays, and restoring it
would re-deliver packets the guest already consumed.

**Reset and power** *(2026-11-29, [audit](docs/audits/reset-wiring-2026-11-29.md)
§ 3)*. [B] The card stores **no MAC**: the IET8900 "IP Dragon" module that
carries the CS8900A ties EEDI to GND (data sheet PB1 p. 2), and the CS8900A
data sheet DS271F4 § 4.6.2 makes the Individual Address undefined after any
reset without an EEPROM. So `onPowerCycle()` puts the configured address
back (`setMacAddress`, else `kDefaultMac` — an [F] stand-in for
"undefined") before the reset; a guest-programmed IA used to survive a cold
boot. `onReset()` is unchanged — a full chip reset that **keeps** the IA —
and both halves are graded, not settled: [F] whether the carrier wires slot
pin 31 (active low) to the module's RESET (J1.6, active high, so through its
74LS04 — [E], an inference from the parts list) is undocumented, and [D]
MAME `uthernet.cpp:55` @ mame0287 resets the chip on Ctrl-Reset while
AppleWin `Uthernet1.cpp:1033` @ 0aee064a does nothing; the kept IA is [F]
(MAME/VICE's "real HW keeps the last set address" is [E]). No driver found
cares: [C] IP65's `reset:` rewrites the IA every time. The software test
that would settle both is in [the measurement disk plan](docs/measurement_disk_plan.md)
§ 1.

Pinned by `uthernet_cs8900_smoke`.

### Uthernet II (W5100)

**Independent IP65 software on the 6502** *(2026-11-09)*: the three
`uthernet2_{ip65,telnet,gopher}_integration` tests run unmodified binaries
from sbabcoc/Uthernet2 through the production CPU, Memory, SlotBus, card and
built-in NAT. IP65 checks DHCP, DNS and TCP echo; the disk utilities check
Telnet negotiation/ANSI/input/FIN and Gopher menu selection/document paging
against local servers. Fixtures, source revision, hashes, notices and the
ROM substitute's limits are in `tests/fixtures/uthernet2/README.md`. No
Internet service, downloaded Apple ROM or libslirp is needed by these tests.

**DISCON waits for the owed tail from CLOSE_WAIT too** *(2026-11-06, bug
hunt 2026-11-01 round 2, NET-1)*. The peer half-closed, the guest SENDs its
answer (`sendData` allows CLOSE_WAIT), the host takes part of it and SEND_OK
is raised; the guest's DISCON then took the abortive arm and dropped the tail
with the fd — the HTTP/1.0 and IRC shape. DISCON with a tail owed now parks the
socket in LAST_ACK from CLOSE_WAIT (FIN_WAIT from ESTABLISHED, as before) and
`poll()` closes it once the tail is out. [B] W5100 datasheet v1.1.6 § 4.2
lists FIN_WAIT and LAST_ACK among the statuses "shown in the process of
connection termination"; [B] RFC 793 § 3.2 places CLOSE from CLOSE-WAIT in
LAST-ACK. The deferred close also raises Sn_IR DISCON now, as the immediate
arm does — § 5.2.1.1's "First method" waits on that bit after the DISCON,
and the deferred path left such a driver waiting for ever — and a tail the
host can no longer send ends in TIMEOUT (§ 4.2 Sn_CR DISCON: "If connection
termination is failed, Timeout interrupt will occur"). Pinned in
`w5100_socket_seam`.

**MACRAW / IPRAW receive raises RECV** *(2026-09-08, bug hunt #6)*:
datasheet § 5.2.3 makes `Sn_IR` RECV mode-independent, and the common `IR`
is derived from `Sn_IR`. Pinned in `uthernet2_w5100_smoke`.

`UthernetIICard.h/.cpp` (card, catalog key `uthernet2`) +
`W5100Device.h/.cpp` (chip). **MAME has no W5100 device** — its Apple II
Ethernet support stops at the Uthernet I — so the reference is AppleWin
`source/Uthernet2.cpp` + `source/W5100.h` (GPL-2.0+, Andrea Odetti),
cross-checked against the WIZnet W5100 datasheet v1.2.8 and the Uthernet
II manual (2018-11-17). Citations in `W5100Device.cpp` are AppleWin line
numbers.

**This is not a packet-level model, and that is the point.** The W5100 is
a TCP/IP *offload engine*: the guest writes a destination address and
port into registers, issues `CONNECT`, then pushes payload at a ring
buffer. All protocol work happens inside the chip. That maps one-for-one
onto host BSD sockets — so each of the four sockets in TCP or UDP mode
owns a real non-blocking host socket, and the card needs **no Ethernet
backend at all** for the traffic anyone actually cares about.

Memory map (32 KB, reached through the indirect window):

```
$0000-$002F  common registers (mode, gateway, subnet, MAC, our IP,
             retry timing, RX/TX memory-size allocation)
$0400-$07FF  four 256-byte socket register banks (S0..S3)
$4000-$5FFF  8 KB TX buffer, carved between sockets by TMSR
$6000-$7FFF  8 KB RX buffer, carved between sockets by RMSR
```

Bus decode: **only A0 and A1 reach the card**, so the four registers
repeat four times across `$C0nX`. The canonical group is `$C0n4` mode,
`$C0n5` addr-hi, `$C0n6` addr-lo, `$C0n7` data. The aliasing is real
hardware behaviour and drivers rely on it, so POM2 masks rather than
range-checks. Auto-increment (mode bit 1) wraps *inside* each 8 KB buffer
instead of spilling into the next region (manual p.12).

**Per-protocol RX header.** The chip prepends a header to received data
in the RX ring, and its size is what `SN_RX_RSR` counts:

| Socket mode | Header |
|---|---|
| TCP (`ESTABLISHED`) | none — raw stream |
| UDP | source IP (4) + source port (2) + length (2) |
| IPRAW | source IP (4) + length (2) |
| MACRAW | length (2) — and it **includes the two length bytes** |

**Virtual DNS** (`Uthernet2.cpp:32-37`) is an AppleWin extension the real
card does not have: bit 3 of a socket's protocol nibble means "the
destination is a hostname". The length-prefixed name lives at socket
offset `$2A-$FF`, `OPEN` resolves it into `DIPR`, and software detects
the extension by reading `PTIMER` as 0. POM2 keeps it — it is what lets a
guest reach `irc.libera.chat` without carrying a resolver — but **resolves
off the CPU thread**: a plain blocking `getaddrinfo()` under `stateMutex`
could stall emulation for seconds. The lookup runs on a detached thread
with a bounded `kDnsWaitMs = 120` wait; on timeout the answer still lands
in a mutex-guarded mailbox that `poll()` folds into the cache on the CPU
thread, so the guest's retry (every practical client retries a failed
connect) succeeds instantly. Toggle: `uthernet2_virtual_dns`.

**Local inbound TCP.** Since 2026-10-17, `LISTEN` opens a nonblocking
desktop listener on `127.0.0.1:Sn_PORT` under `uthernet_allow_loopback`.
Ports below 1024 and POM2's reserved 1985/6502/6503 remain refused.
INIT → LISTEN → ESTABLISHED fills DIPR/DPORT and raises CON; the accepted
stream uses the normal TCP rings. Revoking loopback closes a pending
listener on the next poll. Unsupported/denied/busy requests still return
CLOSED + TIMEOUT and warn once per socket/reset. Snapshots close listeners
and connections; they cannot restore a host TCP session.
LAN-interface mapping, host-port translation and libslirp forwarding remain
unimplemented. Note `Sn_PORT` **is** bound on the host socket for **UDP**
(IPRAW/MACRAW never reach that path — they go
through the `NetworkBackend`, not a host socket) — and deliberately not for a TCP client, because
WIZnet drivers reuse one fixed source port and the second connect would hit
`EADDRINUSE` against the first 4-tuple's TIME_WAIT. That bind is
unprivileged, never a POM2-owned port, and no longer carries
`SO_REUSEADDR` at all (see the fence below).

**Interrupt registers, and the SEND paths the datasheet arbitrates**
*(2026-09-07)*. `Sn_IR` and the common `IR`/`IMR` exist with the usual W1C
semantics (the stock WIZnet `send()` spins on SEND_OK). SEND rules, all
reachable from the stock driver:

* A SEND of **exactly** `Sn_TX_FSR` bytes transmits the full ring — the
  pointers are differenced before being masked (the driver's
  max-throughput path).
* A SEND in a **non-transmitting** state (SYN_SENT, say) does not advance
  `Sn_TX_RD`.
* `SEND_MAC` (`$21`) and `SEND_KEEP` (`$22`) are handled, not `default:`.
* `Sn_RX_RSR` pulls a packet on one byte read only (no tearing), and
  `RTR`/`RCR`/`IMR`/`PMAGIC` writes land.

**Both `Sn_TX` pointer conventions are accepted** *(2026-09-07, round 3)*:
a driver may let `Sn_TX_WR` run free or mask it into the ring itself.
`stagedTxBytes(rd, wr, size)` (`W5100Device.cpp:88`) takes the unmasked
difference when it *can* be a byte count (`wr - rd <= size`) and the modulo
when it cannot, so both conventions produce the same length.

**The guest is inside the loopback perimeter** *(2026-09-07, round 3 — S1)*.
A W5100 socket is a **host** socket, so without a fence a guest program
could `CONNECT` to `127.0.0.1:6503` and drive POM2's own AI control server,
which reads a loopback peer with no `Origin` as native. The same escape
exists through libslirp's virtual router at `10.0.2.2`, so the two are
fenced together (§ [Network backends](#network-backends)).

`checkDestination(addr, allowLoopback)` (`W5100Device.cpp:170`) refuses
`0/8`, `127/8`, `169.254/16`, `224/4` and `240/4`; RFC 1918 stays allowed,
because a LAN is what a period network client is for. A refusal is reported
in the chip's own language — `clearSocket()` → `SOCK_CLOSED` plus `TIMEOUT`
in `Sn_IR` — the failure every driver already handles. `localPortAllowed()`
(`:205`) additionally refuses a guest-chosen source port below 1024 or
one POM2 itself listens on (6503 AI server, 6502 SSC telnet, 1985 FujiNet SP);
it falls back to an ephemeral port and logs once rather than failing the
socket. The UDP bind no longer carries `SO_REUSEADDR`
(`W5100HostSockets.cpp`): on BSD that let a guest socket bound to
`INADDR_ANY` share a port a host program already held, and siphon its
datagrams.

The opt-in is `setAllowLoopback(bool)` (`W5100Device.h:303`), default
**false**, driven by the `uthernet_allow_loopback` setting
(`MainWindow_SlotConfig.cpp:516-517`) — the same key that opens libslirp's, since
opting one card out only moves the escape to the other.

**Virtual DNS is a channel, so it is validated and rate-limited.** The
length-prefixed name the guest writes went to `getaddrinfo()` raw and at any
rate, and reached a log line with its control bytes intact — an exfiltration
path out of a machine that is otherwise fenced. `isValidHostname`
(`W5100Device.cpp:119`) enforces the RFC 1123 charset and the 253/63
length limits, and `W5100NameResolver::takeRateToken`
(`W5100NameResolver.cpp:74`) is a token bucket — `kResolvesPerSecond = 4`,
burst 16 — consumed only on a cache miss.

**Declined with reasons** (reviewed, not defects): `Sn_MR` MULTI/ND is a
feature POM2 does not offer rather than a wrong answer; the PacketPage
frame-buffer window and `Rdy4TxNOW`-on-the-odd-read are datasheet-correct
([B]) or MAME parity ([D]) with no higher source read for them.

**Snapshot**: only the datasheet-defined regions are saved — the reserved
holes (`$0030-$03FF`, `$0800-$3FFF`) carry nothing and would just bloat
the rewind delta. Buffer geometry is *derived*, rebuilt from RMSR/TMSR on
load rather than stored. A live TCP connection or UDP binding **must come
back CLOSED**: the peer moved on while the ring was rewound and the fd is
gone, so pretending to still be `ESTABLISHED` would hang the guest. The
raw modes carry no host state and do come back. Pinned.

Pinned by `uthernet2_w5100_smoke`, which includes a **real TCP session**
against a loopback listener the test opens itself (OPEN → CONNECT → SEND
→ RECV → CLOSE, deliberately with no `NetworkBackend` plugged, proving
the no-backend claim above).

**WASM**: there is no usable BSD-socket API in the browser, so the
TCP/UDP paths compile out and those modes stay `CLOSED` (same treatment
`SuperSerialCard` gives its telnet listener). The register model, the
rings and MACRAW/IPRAW are unaffected.

**A discarded datagram is one datagram, not the socket** *(2026-09-08, bug
hunt #8)*. A real W5100 answers an undeliverable datagram with nothing at
all, so `W5100HostSocket::send` classifies `ENETUNREACH` / `EHOSTUNREACH` /
`ECONNREFUSED` as `Discarded` on a UDP socket (the receive path has since
SocketCompat.h trap 7) and the device keeps the socket; `Failed` still
tears it down (`clearSocket`). Pinned in `w5100_socket_seam` at the device
level; the host errno half is unpinned because no unprivileged probe could
raise one.


### Printer card (parallel, synthetic)

`PrinterCard` (`PrinterCard.h/.cpp`) — host-side spool that captures every
byte the Apple II "prints" through `PR#n` into a `std::vector<uint8_t>`
the UI saves to `.txt` (the ImageWriter turns it into paper and PDF — § ImageWriter). No PROM dump
required; the synthetic 256-byte slot ROM only does the PR#n CSWL/CSWH
hook + a 4-byte output trampoline.

Slot ROM layout (s = slot, slotHi = $C0+s):

```
$Cn00  4C 20 ss   JMP $Cn20            (skip the Pascal sig region)
$Cn05  38         Pascal 1.1 sig 1     (SEC)
$Cn07  18         Pascal 1.1 sig 2     (CLC)
$Cn0B  01         Pascal firmware rev
$Cn0C  10         Pascal device class = printer (class 1)
$Cn0D  40 43 48 4E  PINIT/PREAD/PWRITE/PSTATUS offsets ($Cn40-$Cn5F)
$Cn20  48         PHA                  ; the first character, from COUT
$Cn21  A9 lo      LDA #<cout           ; a label, not a fixed $31
$Cn23  85 36      STA CSWL
$Cn25  A9 ss      LDA #slotHi
$Cn27  85 37      STA CSWH
$Cn29  68         PLA
$Cn2A  4C lo ss   JMP cout             ; print it (an RTS here dropped the
                                       ; 'H' of PRINT "HELLO", 2026-10-23)
$Cn31  8D 91 c0   STA $C0(8+s)1        ; data port write
$Cn34  60         RTS
```

Data port at `$C0(8+s)0` **and** `$C0(8+s)1`: write enqueues the byte
verbatim (no high-bit strip — the UI/spoolText() does that), read returns
$FF (always ready) on every offset. Other device-select offsets ignore
writes.

Two offsets, because there are two ways in, and this section used to
describe neither correctly (it claimed offset 0 with a `!(low4 & 0x03)`
mirror mask, and a `romBankHigh_` flip that belongs to the Grappler):

* **Offset 1** is what the trampoline above writes — the `PR#n` + COUT
  path, i.e. how BASIC, DOS and the Monitor print. For a long time it was
  the only offset the card decoded.
* **Offset 0** is the data latch on the real Apple Parallel Printer
  Interface, and it is where software that drives the card DIRECTLY
  writes. Graphics software does exactly that: The Print Shop's "Apple
  Parallel Interface" driver never reads our ROM at all — character to
  offset 0, a copy to offset 2 as the strobe, poll offset 4 for ready. With
  offset 1 alone its whole `ESC G` page was dropped while offset 4 answered
  "ready", so it reported the job printed and nothing came out
  (2026-08-18).

**Offset 2 is deliberately NOT a data port**: the strobe carries a copy of
the byte, so decoding it too would double every character. Pinned by
`printer_card_smoke::testDirectDriveParallelStream`, which replays the
traced Print Shop access pattern and requires exactly one spooled byte per
character.

The Pascal 1.1 entry block **is** implemented (`PascalPrinterRom.h`,
shared with the Grappler+ stub): PINIT returns X=0, PREAD answers X=3
(illegal: a printer has no input), PWRITE stores A to the data port,
PSTATUS says "output ready, no input". Until bug hunt 2026-09-29 both pages
published the signature over NOP fill, so a Pascal caller's PINIT ran a
sled off the page. Pinned by `printer_card_smoke` and `grappler_card_smoke`.

**Free-slot pick on II / II+ / //e** via the Slot Configuration panel.
It is **not** a //c/+ built-in: those profiles place a real serial
`ssc` at slot 1 ("printer port") and slot 2 ("modem port"), matching
the //c hardware (`SystemProfile.cpp:178-179,234-235`, `cfgAppleIIc /
cfgAppleIIcPlus`). POM2 *used to* substitute a synthetic parallel
PrinterCard at the //c slot-1 built-in, but that diverged from the
real //c serial printer port (and from MAME's `apple2c`) and was
reverted — see the comment at `SystemProfile.cpp:171-177`.

Pinned: `printer_card_smoke` — ROM fingerprint + data-port spool
semantics + CPU-driven `PR#1` + 3 COUT-style writes flow.

### Grappler+ (Orange Micro)

`GrapplerCard` (`GrapplerCard.h/.cpp`) — ROM-gated parallel printer
card. Catalog key `"grappler"`, default slot 1. Adds two things over
`PrinterCard`:

* **4 KB real ROM** (`roms/grappler_plus.bin`, also accepted:
  `roms/grappler+.bin`, `roms/grappler.bin`). First 256 B map at
  `$CnXX`; the lower 2 KB of the 4 KB EPROM are mirrored into the
  shared expansion-ROM window at `$C800-$CFFF` so Grappler-aware
  software (e.g. AppleWorks "Printer = Grappler+") finds the ROM
  fingerprint. Wrong-size or missing dumps are rejected with a log
  warning; the card falls back to a synthetic stub identical in
  shape to `PrinterCard` so `PR#n` still works.
* **Spool semantics identical to PrinterCard.** Data port at
  `$C0(8+s)0` enqueues bytes verbatim (masked to 7 bits when the S1:1
  MSB switch is open, MAME `data_latched`); the host UI saves the spool
  as `.txt` and the ImageWriter renders it as paper.

**The S1 printer-type DIP decides which dialect the firmware speaks** —
and getting it wrong is the single most confusing failure mode this card
has. Bits 2-0 of S1 read back at status bits 6-4; the firmware branches
on them. Captured from the real 4 KB dump, `^I G` (HGR screen dump) on
the same picture:

| S1 2-0 | Printer type | Bytes the firmware emits |
|---|---|---|
| 000 | Epson series (MAME's default) | `ESC A <07>` … `ESC K <18><01>` + **binary** graphics |
| 001 | NEC 8023 / C. Itoh 8510 / DMP 85 | `ESC T14` … `ESC S0280` + graphics |
| 101 | Apple Dot Matrix | `ESC T14` … `ESC G0280` + graphics |

POM2's printer is an ImageWriter II, which speaks the C. Itoh dialect:
`ESC G nnnn` with **ASCII digit** counts. Fed the Epson stream it reads
`ESC A` as "1/6 in line spacing" (no parameter), `ESC K <18>` as a ribbon
colour change, and then prints every graphics byte as a character —
32 sheets of noise in double-width, which is exactly what a real desk
with the switches set wrong would produce. So POM2 **defaults S1 to
Apple Dot Matrix (101)**, not to MAME's Epson, and exposes the switch as
*Card emulates* in the ImageWriter panel's *Printer settings* (persisted
as `grappler_printer_type`), with a warning when it is set to a dialect
this printer does not speak.

**BUSY/ACK**: see [§ ImageWriter](#imagewriter-ii-printer-host-side) —
the firmware's per-byte wait loop spins on the ACK bit, so the host
printer's input-buffer state is what throttles a printing guest.

**The rest of the cable** — SELECT, PAPER EMPTY and "no printer at all" —
is `setOnline` / `setPaperOut` / `setPrinterConnected` (status bits 1/2/3).
A byte strobed while the printer cannot take it is held and delivered with
its ACK when it can. Set from `--printer-port N:online=…,paper=…,printer=…`
or `POST /printer-port`; detail in [printer-detection § 7](docs/printer-detection.md#7-grappler).
Pinned by `grappler_printer_state`.

**Bank switching is modelled.** Real Grappler+ exposes the upper
2 KB of its 4 KB EPROM via a bank-select write. POM2 mirrors this:
a data-port write with `low4 & 0x01` set raises `romBankHigh_`
(`GrapplerCard.cpp:216`); the expansion window then serves the upper
2 KB (`rom_[(offset & 0x7FF) | 0x800]`, `GrapplerCard.cpp:254`).
Any `$CnXX` **read or write** drops the bank low; the flag round-trips
through snapshot. `grappler_card_smoke` asserts both banks are
distinguishable.

**Pinned against MAME `bus/a2bus/grappler.cpp`** (2026-07-28 audit,
line ranges cited at every ported block in the .cpp): status byte
layout (`read_c0nx:699-709`), register decode incl. the A1-before-A2
IRQ priority (base `write_c0nx:547-575` + overlay `:711-745`), ROM
side effects (`read_cnxx:578-583` — bank drop + ACK-gated A6 mask;
`write_cnxx:586-591` — a bus-conflict write also drops the bank, now
modelled via `slotRomWrite`), `$C800` banking (`read_c800:123-126`,
`set_rom_bank:160-165`), S1 DIPs (`INPUT_PORTS:498-511`). The audit
fixed one silent divergence: **reset no longer clears the ROM bank** —
MAME's `reset_from_bus` (`:536-539`) and `device_reset` (`:777-787`)
touch only the ACK latch and IRQ flip-flop; the U2D bank flip-flop is
not wired to bus RESET. Deliberate divergences, documented in the code:
the 7-clock /STROBE pulse timer (`:795-808`, `:839-849`) collapses to
instant (the synthetic printer consumes at latch time, no observer);
MAME's edge-driven IRQ flip-flop is derived as the equivalent level
`ack && !disable`; and `ackEffective()` (ACK gated by host BUSY) is
POM2's back-pressure model, not MAME's (MAME reads a live centronics
/ACK line POM2 has no equivalent of).

Source: markadev/AppleII-RevEng/Orange-Micro-Grappler+ (4 KB
EPROM dump). Pinned: `grappler_card_smoke` — stub ROM fingerprint
+ data-port spool + ROM-load size gate + bank-select round-trip
(incl. reset-keeps-bank + write_cnxx drop) + S1 printer-type/MSB DIP
+ the BUSY→ACK handshake.

**The other parallel cards and the outside controls** live in
`docs/printer-detection.md`, not here: the Grappler (1981, catalog
`grappler1`, `GrapplerClassicCard`) and the Apple Parallel Interface
(`pic`, `AppleParallelCard`), both driving a `CentronicsPrinter`, are §§ 8-9;
reading and setting a slot's printer side from the CLI / HTTP / library
(`PrinterPortControl`), the per-slot bus-access log (`SlotBus::enableAccessLog`)
and stream→PNG (`PrinterRender`) are § 12. Pinned by `parallel_cards`,
`printer_detection` and `printer_coordinator`.

### Print history (`PrinterHistory`)

Printouts that outlive the session. `ImageWriter`'s own sheet stack is capped
at 32 and dies with the process; this writes every ejected sheet to
the per-user `printouts/history/` as a PNG plus a tab-separated index carrying the printer,
ribbon, paper size and raster dimensions. The ImageWriter panel lists them
newest first and puts one back on the canvas when clicked.

**Not JSON**, deliberately: POM2 has only a flat one-level JSON *extractor*
(`AiControlJson.h` `jsonParseValueAt`), not a document parser, and growing
one to read a few dozen index lines is not worth
it. Tab-separated text also survives a truncated final line and can be read in
a terminal.

**Four traps, all pinned by `printer_history`:**

- **Archive against the MONOTONIC eject counter** (`ImageWriter::sheetsEjected`,
  added for this), not `completedPageCount()`. The page stack is capped and
  reused, so a form-feed burst between two frames pushes sheets off it and a
  count-based archiver loses them silently. When the archiver cannot reach
  everything it logs how many it missed rather than pretending.
- **Archiving runs on every path** through `pumpImageWriter`, including the
  "no source this frame" early return: a job already in the printer's buffer
  keeps ejecting after its card is unplugged.
- **The filename counter resumes** from the index on load. Restarting it at 1
  would clobber an existing PNG and show two history rows of the same image.
  It resumes **from the directory, not only from the index**:
  `highestPageFileNumber()` scans the directory and
  `resumeCountersFromDirectory()` (`PrinterHistory.cpp:171`) advances
  both counters past it, on both paths — including the two that skip the
  sweep (a bad index, a missing one), where a counter left at 1 would
  overwrite the oldest printout.
- **The index is written to a temp file and renamed.** A crash mid-write
  leaves the previous index intact; an unrecognised index yields an EMPTY
  history rather than rows pointing at files POM2 cannot vouch for.

**A bad index must not delete the printouts** *(2026-09-07)*. The sweep
that removes every PNG the index does not mention runs **only behind an
index that actually parsed** (`PrinterHistory.cpp:205-240`); a bad one is
renamed `<index>.bad-<stamp>` (the user may want to look at it, and a fresh
index is written on the next page) and every PNG is left where it is. The
writer thread has a liveness predicate: if it died, the wait fails instead
of hanging the window, and the respawn re-checks that liveness **under the
same lock that pushes the page** (`startWriter`,
`PrinterHistory.cpp:443`), because `writerAlive_` is cleared during the
old writer's unwinding. A writer that dies disowns its queue on the way out
(its `AliveGuard`, `:498`), moving every unwritten item into
`failedFiles_` so the page is *reported lost* rather than silently held.

Capped at 200 pages, deleting the PNGs as well as the rows — an emulator left
running must not quietly fill a disk.

**Two POM2s on one history** *(2026-11-18)*: merge, pick the page number,
write the index and delete the evicted files are one step under a lock on
`printouts/history/index.lock` (an empty file, never deleted; `flock` with a
2 s bounded wait, then unlocked with one warning — a hung peer must not
freeze the render thread). Never held across a PNG encode. Erase and clear
merge first, so they act on the other instance's rows too. Pinned by
`printer_history` (two instances, two threads, 80 pages).

### Printer sound (`PrinterSoundDevice`)

**Three voices, in this order of precedence.** (1) The optional
user-supplied Virtual ][ "Matrix Printer" loop, when `mechanical_sound_bank =
virtual2` and it decoded (below) — the user's explicit choice. (2) **Recorded
ImageWriter II takes**, the default whenever `roms/printer_samples/` is present
(it ships, CC BY 4.0, Scott Lawrence's ImageWriterIISimulator recordings —
`roms/printer_samples/README.txt`): `PrinterSoundDevice::loadRecordedBank`,
setting `printer_sound_recorded` (default true), Mixer ▸ "Recorded ImageWriter
II sounds". (3) Otherwise the head buzz, the carriage-return sweep and the
platen motor are **synthesised noise grains**, ported from mikedaley/web-a2e
`printer-sound.js` (MIT, Shawn Bullock) — the rest of this section.

**Why grains.** A dot-matrix impact is a short broadband NOISE click, not a
tone: the head energy sits near the basic printing frequency (~900-1000 Hz)
with a skirt to ~5 kHz and no clean fundamental. Using an oscillator is what
makes a printer emulation *sing* rather than clack, so every voice is
bandpassed noise with a wide Q.

One **grain** per printed character (11 ms, ~1500 Hz) or line feed (40 ms,
~950 Hz), and grains are **spaced along the audio timeline** instead of all
starting when the event arrived. That is the whole trick: at print rate they
overlap and fuse into the familiar continuous buzz, while a lone character is
one tick — so print density drives the texture with no extra machinery.

**Web Audio → pull mixer.** The reference schedules on an `AudioContext`
timeline. POM2's mixer pulls a mono float buffer, so the timeline becomes an
audio FRAME COUNTER the audio thread advances and the UI thread reads when it
stamps a grain — the same arrangement `FloppySoundDevice` documents for its
step cadence.

**The load-bearing detail** is the cap on how far ahead the scheduling cursor
may run (0.2 s). A full-black screen dump is tens of thousands of strikes
arriving in one UI frame; at 5 ms spacing that is *100 seconds* of buzz still
rattling long after the page is finished. With the cap the burst simply THINS.
`printer_sound` fires 20 000 strikes and asserts the noise is over in ~0.2 s.

**No `emuCycles` here, unlike the floppy** — and the printer plan's § 9 was
wrong to say otherwise. `FloppySoundSink::step` carries a cycle stamp because
the guest drives the stepper directly and disk turbo collapses the wall-clock
gaps. `ImageWriter` consumes its queue on its own wall-clock pacing
(`tick(double dt)` at the head's cps), so a job fired in at any speed still
prints at the head's own rate (250 cps draft / 45 cps NLQ on the
ImageWriter II) and these events are already in real time.

**The grain cursor is strictly increasing** *(2026-09-09, bug hunt #13)*:
`schedule()` drops a grain once the cursor sits *on* the `kMaxAheadSeconds`
cap (`>=`), not only past it. With `>` the clamp parked the cursor on the
cap and every later grain shared its frame — a line's worth of attacks
summed after each carriage return. → [§ The crackle detector](#the-crackle-detector-2026-09-09).

**The Virtual ][ bank** *(2026-09-28)*. With `mechanical_sound_bank =
virtual2` and the local "Matrix Printer" recording decoded
(`loadSample` / `sampleReady`), `setSampled(true)` makes strikes, feeds and
returns hold that loop running (`armLoop`, ~80 ms per strike, a feed's or
sweep's length) instead of scheduling grains. The recording is commercial
and is installed locally into `roms/virtual_ii_sons/` (never tracked, deny-listed from packages) → [§ Floppy mechanical sounds](#floppy-mechanical-sounds).

### Screen dump (`PrinterScreenDump`)

"Print what is on screen", as the dot-matrix bit-image stream a period driver
would have produced. Ported from the design in mikedaley/web-a2e's
`src/js/printer/screen-dump.js` (MIT).

**The rule that makes it honest: it synthesises a WIRE FORMAT and pushes it
through the printer's real parser.** Nothing paints a page pixel. The dump
emits the same `ESC G` bytes a Grappler ROM or Print Shop drives the head
with, hands them to `ImageWriter::queueBytes`, and lets the existing bit-image
path do the work — so it obeys the ribbon, the pacing and the paper, lands in
the tray and the PDF export, and cannot drift from what a real driver sends.

The head prints a **band** at a time: 8 vertical dots packed into one column
byte, one byte per horizontal position, then a feed to the next band. The
framebuffer walk is the same for every printer in the family; only four things
differ between heads, which is why they sit in one place rather than through
the loop:

| | C. Itoh / ImageWriter / DMP | Epson FX-80 |
|---|---|---|
| Graphics command | `ESC G` | `ESC *` |
| Column count | 4 ASCII digits | 2 binary bytes |
| Top-dot bit | **bit 0** | bit 7 |
| Band feed | `ESC T 16` (16/144 in) | `ESC 3 24` (24/216 in) |

`ESC n` (9 cpi, 72 dpi graphics) is selected first so one screen pixel is one
dot and the aspect ratio survives; 16/144 in is exactly 8 dots at 72 dpi, so
bands abut with no seam and no overprint.

**Auto-invert** picks polarity from lit density: the screen is light-on-dark
and paper is the reverse, so dumping a text screen without inverting floods
the sheet.

Pinned by `printer_screen_dump`, whose central assertion is a **round trip** —
build the stream from a known framebuffer, run it back through `ImageWriter`,
and check the picture comes out. That pins scanner and parser against each
other; a dump that agreed only with itself would be a screenshot with extra
steps.

### ImageWriter II printer (host-side)

**Who may put a sheet in the tray** *(2026-09-09, bug hunt #15)*. Two
rules, both pinned by `printer_paper_tray`. (1) `clearAll()` wipes the
platen *before* the `resetPrinter()` power cycle (which ejects whatever is
still on the platen rather than discarding it), so a cleared tray stays
empty and nothing reaches the print history; the `sheetsEjected_`
odometer stays monotonic on purpose (rewinding it would make the archiver
skip real pages later). (2) A form feed in the *data stream* is paper
motion the guest asked for and ejects unconditionally — the C. Itoh head
does, and `imagewriter_smoke`'s `ESC R 999 <FF>` case pins it — while
`formFeed()` is the front-panel button with the panel's own "not if the
sheet is blank" rule; the ESC/P and Diablo 630 parsers route the guest's
`$0C` the first way. Fixed since (commit `cdc8db20`):
`findPostScriptInterpreter` used to find nothing on a stock Apple Silicon
Homebrew because `/opt/homebrew/bin` is group-writable by `admin` and
`ChildProcess::findOnPath` refused such directories; on macOS a directory
writable only by the `admin` (gid 80) or `wheel` (gid 0) group is now
accepted — any other group, and the world bit, are still refused.

**The DMP eats `ESC g`'s graphics body** *(2026-09-08)*. A head drops a
command it has no hardware for after collecting its parameters
(`modelIgnoresEsc`), which for `ESC g nnn` left the nnn×8 data bytes
streaming on as text. `printCharInternal`'s ignore gate now sets the bit
image up with `swallow` for that one command, exactly as `kEscPGates` does
on the Epson head. Pinned by `testDmpSwallowsEscGBody`.

**Two escape-sequence rules** *(2026-09-08, bug hunt #5)*. `ESC V` /
`ESC U` raise `msb_` so their pattern byte survives parameter collection,
and `armRepeat` / `printRepeatUnit` then restore what switch B-6 asks for
(not a constant 0, which would re-arm the 7-bit mask under a high-ASCII or
MouseText driver). On the FX-80 head, `ESC R n` (charset) runs the C. Itoh
`updateSwitch()` but keeps the margins — an FX-80 spells
skip-over-perforation `ESC N` / `ESC O`, not switch B-3. Pinned in
`imagewriter_smoke`.

**Character ROMs (2026-08-10).** Glyphs no longer come from POM2's bundled
CP437 font. `src/ImageWriterRom.h` is GENERATED by
`tools/import_printer_roms.py` and carries ten banks — ImageWriter II
correspondence / draft / NLQ, each fixed and proportional where the hardware
had one, plus the ImageWriter I pair, the Apple DMP pair and the Epson FX-80
face — with the seven locale substitutions per bank. Consequences:

- **`ESC a n` now changes the page** (0 = correspondence, 1 = draft, 2 = NLQ,
  Table 4-1). It used to be swallowed, and "NLQ" was only the host's *pacing*
  knob. `Quality` (guest, `ESC a`) and `Speed` (host, cps) are now separate on
  purpose.
- **Proportional is proportional.** `ESC p` / `ESC P` advance by the glyph's
  own escapement over the pitch's dot unit (144 / 160 per inch), not by a
  fixed cell. `hmi_` still outranks both — an explicit motion index is the
  guest saying "move exactly this far".
- **International sets are the ROM's own substitutions**, not the nearest
  CP437 stand-in.

The CP437 font is KEPT as the fallback for anything a bank does not carry, and
as the one-file revert if the provenance question below is ever answered "no".

**Provenance.** The tables are transcribed from the dot patterns Apple
*published* in the ImageWriter / ImageWriter II Technical Reference Appendix C
(via mikedaley/web-a2e, MIT). They are not chip dumps; the transcription is
MIT, the typeface design is Apple's. Same class as the AppleWin SSI263 phoneme
blob — see `docs/lle_vs_hle.md` and `docs/printer_plan.md` § 3.

**Two generator traps**, both of which compiled clean and printed wrong:
a backslash ending a `//` comment continues it onto the next line (`$5C` is
`\`), which silently dropped one glyph per bank into a fixed-size array; and
the row comments contain `{` and `}`, which broke a brace-walk parser.

**Four heads (phase C)** — eleven since: `IwModelProfile` (`kModels`,
`ImageWriter.cpp:168`) has a row per `IwModel` — ImageWriter II, ImageWriter
I, Apple DMP, Epson FX-80, C. Itoh Prowriter 8510A, NEC PC-8023A, Epson
MX-80, MX-80 with Graftrax, RX-80, and the LaserWriter's Diablo 630 and
PostScript modes (`IwLineage`: C. Itoh, ESC/P, Diablo, PostScript — the
last delegated to Ghostscript; [docs/printer_plan_2.md](docs/printer_plan_2.md)).
At phase C it was the first four (the FX-80's row existing mainly to carry
`escP` and its own bank — see below), and `setModel()` power-cycles into one. The three C. Itoh heads share the
8510 command set (the II is a backward-compatible
superset), so what varies is DATA, not code paths: which ROM banks exist,
whether there is a four-band colour ribbon, which ESC codes the head has no
hardware for, the power-on pitch (the DMP comes up at Pica 10 cpi, the two
ImageWriters at Elite 12), and the carriage rate.

An absent command is **consumed with its parameter bytes and dropped** — the
manuals' rule is that an unrecognised code goes away with its ESC, and letting
the parameter fall through prints it as text. The trap when implementing that:
the early return must still clear `escCmd_`, or the parser stays armed and eats
the rest of the job. (It did, first time.)

Note the ImageWriter I and DMP correspondence banks are currently
byte-identical to the II's upstream — web-a2e seeds them from it. POM2 keeps
them as separate banks anyway so a future divergence lands automatically, and
`printer_glyph` deliberately does not assert that the faces differ.

**The Epson FX-80 row is NOT another C. Itoh data variation.** It
is a different lineage, so `IwModelProfile::lineage` (`IwLineage::EscP`) routes it to a SECOND PARSER
(`processEpsonChar` / `execEpsonEscape`) over the same page, dot plotter,
ribbon, pacing and paper. The two grammars collide outright — `ESC G` is
graphics on the C. Itoh family and double-strike on ESC/P, `ESC A` is 1/6 in
spacing on one and n/72 in on the other — which is precisely why they cannot
share a dispatch, and the test asserts that collision directly.

Its graphics take **two binary count bytes and bit 7 as the top dot**, both the
opposite of the C. Itoh spelling; `bitGraph_.msbTop` carries that. Getting it
backwards mirrors every image vertically in 8-pixel stripes and still looks
like a picture, so it is pinned by a round trip rather than by eye.

Commands POM2 does not implement (user-defined characters, the VFU, nine-pin
graphics, tab lists, margins) are CONSUMED WITH THEIR PARAMETERS. That is the
difference between a missing feature and gibberish on the page. And
`resetPrinter()` clears the ESC/P collector, or a reset mid-command leaves the
parser eating the start of the next job.

**Front panel (phase D).** `setPowered()` / `setOnline()` gate the input path
and nothing else — switching a real printer off does **not** eject the sheet or
wipe it, which is exactly what distinguishes them from `powerCycle()`.
`setPaperDimensions()` takes any size in 1/4" steps, clamps to the tractor's
range, and writes back what it *committed* so a caller cannot end up believing
it got a size the printer refused.

Design notes and the remaining phases: [docs/printer_plan.md](docs/printer_plan.md).


`ImageWriter` (`ImageWriter.h/.cpp`) is the **printer**, not an interface
card — it never appears in the slot catalog. Whatever printer interface
card is plugged (`PrinterCard`, `GrapplerCard`, or the `CentronicsPrinter` behind a `grappler1` / `pic`) spools bytes; the UI's
per-frame `MainWindow::pumpImageWriter()` streams them into the printer
via `drainSpoolFrom(consumed, out)`, and `ImageWriter_ImGui` shows the
resulting page. Card → cable → printer, in that order, exactly like the
real desk.

**Ported from greg-kennedy/ImageWriter** ([D] `imagewriter.cpp` — the
GSport / KEGS / DOSBox lineage by Christopher G. Mason), itself written
against Apple's *ImageWriter II Technical Reference Manual*
(ISBN 0-201-17766-8) and *ImageWriter LQ Reference Manual*
(ISBN 0-201-17751-X). Command dispatch, the soft-switch model, the
density tables and the colour encoding are line-for-line ports with the
reference's line ranges cited in the code. Where the port and Apple's
manual disagree, the manual ([B]) wins — see the deliberate deviations and
the bug hunt #4 corrections below.

**Page raster** — one byte per pixel, `yyyxxxxx`: low 5 bits = ink
intensity (31 = full), top 3 bits = ribbon band. The bands are chosen so
that OR-ing two inks mixes them the way overprint on a real four-band
ribbon does:

```
001 magenta   010 cyan     100 yellow
011 blue      101 red      110 green      111 black
```

so magenta|yellow = red, cyan|yellow = green, all three = black; index 0
is blank paper. `ESC K n` picks the band. `pageToRgba()` expands through
`indexToRgb()`, which is `FillPalette` (`imagewriter.cpp:101-114`) in
closed form.

**The carriage stops at the right margin — in graphics too** (2026-08-17,
bug hunt 8 round 2). `printBitGraph` used to advance `curX_` per dot column
with no margin test, unlike every other head-motion path here (the text
advance wraps on `rightMargin_`; `ESC F`/`ESC '` refuse to cross it), so an
over-long bit-image run walked the head off the sheet: `ESC V 9060 <col>` at
80 dpi parks it 113 inches out on an 8.5-inch page, and the pacing model
charged carriage travel for all 9 060 columns — 22 emulated seconds of BUSY
printing nothing, since `fillDots` clips to the raster. A column starting at
or past `rightMargin_` is now **discarded** (never wrapped — wrapping a bit
image corrupts it; the hardware loses the excess of an over-long graphics
line), the head parks against the stop, and `byteCost` charges nothing for a
carriage that is not moving. `rightMargin_` is only ever the paper width, so
this drops exactly what the raster clip was already dropping: the ink on the
page is unchanged, which is the property `imagewriter_smoke` pins (an
over-long run must produce the byte-identical page an exactly-fitting run
produces).

**Colour is a ribbon, not a mode.** `Ribbon::FourColour` (default) /
`Ribbon::Black` models which cartridge is fitted: with the black one the
printer still accepts `ESC K` and prints band 7 anyway, exactly like the
hardware. Nothing host-side "enables" colour — the guest has to ask, and
most drivers only do so when their own setup names a colour printer
(Print Shop emits `ESC K` only for "Apple Imagewriter II **(C)**"; its
(M) driver never does). Persisted as `imagewriter_ribbon`.

**Text is dot-matrix, not TrueType.** The reference needs SDL 1.2 +
FreeType; POM2 links neither — glyphs come from the transcribed character
ROM banks (`ImageWriter::romGlyph` / `currentBank()`, see § Character ROMs
above), with the repo's 8×8 CP437 font as the fallback for anything a
bank does not carry. That is *closer* to the hardware, not further: an
ImageWriter draft cell really is 8 dots wide at the pitch's density and
8 pins tall at 1/72 in, so a character and a graphics column go through
the same plotter (`fillDots`). Bold = 1.5× dot width (what a
half-dot-offset second pass leaves on paper); italics shear one dot over
the cell height; double-width halves `actcpi`. Proportional mode
(`ESC p` / `ESC P`) advances by the glyph's own ROM escapement
(`ImageWriter::glyphAdvance`), not a fixed cell.

**Dots are painted as the page-pixel interval they cover**, replacing the
reference's `pixsize` + "Primative scaling function" fudge
(`imagewriter.cpp:1556-1573`). Adjacent dots abut at any page DPI, so
graphics dumps have no seams and no doubled columns.

**Bit images**: `ESC G/S/g nnnn` (8-pin columns, 72-160 dpi) and
`ESC C nnnn` (24-pin LQ columns over 3 bytes, 216 dpi vertical);
`ESC V` / `ESC U` are the repeat-column forms. Bit 7 is **never** masked
inside a bit image — it is pin 8. Everywhere else soft switch B-6 strips
it, which is what makes Apple II `COUT` output (always bit-7 set) print
as plain ASCII.

**Line feed after CR is auto-detected** (`AutoFeed::Auto`, the default).
SW A-8 has three right answers and no user should have to guess which:

| Sender | Sends | Printer must |
|---|---|---|
| `PR#n : PRINT` from BASIC | CR only | feed — else the listing overprints one line |
| Any real driver, and the Grappler+ firmware | CR **+** LF | not feed — else everything double-spaces |
| A colour driver (Print Shop) | bare CR **between passes** | not feed — the yellow/cyan/magenta passes must overprint the same line |

`Auto` feeds on CR until it sees the guest send its own LF immediately
after one; that LF is then swallowed (one advance, not two) and CR stops
feeding for the rest of the job. All three cases come out right with
nothing configured. Getting this wrong is not subtle: with the printer
always feeding, Print Shop's colour passes march down the page as a
coloured staircase instead of forming one line. `On`/`Off` pin the switch;
a power cycle re-arms the detector — and so does the guest's own `ESC c`
("initialize printer"), which is the **only** thing a guest can send that
does. That matters because the latch was otherwise scoped to the host
session rather than the job: once one CR+LF driver had latched it, every
later `PR#n : LIST` printed its whole listing overprinted onto one black
line with nothing in the guest able to clear it. `ESC c` is safe as the
re-arm point precisely because Print Shop separates its colour passes
with a bare CR and never sends it. Pinned by `imagewriter_smoke`
(`testAutoLineFeedDetection`, cases 7 and 8).

**Deliberate deviations** from the reference. The first two are cosmetic
ports; the four after them are reference *bugs* that put visibly wrong
ink on paper, checked against the *ImageWriter II Technical Reference*
and pinned by `testCommandBoundsAndTabs`:

- `resetPrinter()` leaves bold off (the reference sets `STYLE_BOLD` at
  `imagewriter.cpp:289` to fatten a thin TrueType face — on a dot-matrix
  cell that just smears).
- `spacesToZeros` normalises only the *digit* positions of a parameter
  string, so `ESC R nnn ' '` repeats a space instead of printing zeros.
- **HT/VT go to the nearest stop**, not the farthest. The reference
  (`imagewriter.cpp:1131-1141`) keeps overwriting its candidate as it
  scans, so with stops at 10/20/30 the first TAB jumped to 30 and every
  later one was a no-op — one ragged column instead of a table.
- **`ESC 1`..`ESC 6` add n/120″ of intercharacter space**, they are not an
  absolute head position. The reference assigns `curX_ = n/unit`
  (`imagewriter.cpp:665-678`), so `ESC 3` mid-line threw the head from
  1.25″ back to 0.02″ — outside the left margin — and destroyed every
  justified line a proportional driver produced.
- **`ESC c` ejects the sheet on the platen instead of binning it.** The
  reference discards it (`imagewriter.cpp:315`) and can afford to: it
  wrote each page to disk as it went. Here the sheet exists nowhere else,
  so a short report with no trailing form feed vanished the moment the
  next program sent its init. A blank platen still does not eject, the
  same rule the FORM FEED button follows.
- **`ESC H` and `ESC L` clamp to the sheet.** `ESC H 0000` set a
  zero-length page so every line feed ejected — three LFs, three sheets,
  and a real job rolled the whole 32-page stack away in blanks. `ESC L
  999` put the left margin 83″ out and every page came out blank; `ESC L
  000` gave a negative margin that clipped the first character. All
  silent. A margin or page length off the paper is a garbled parameter,
  not an instruction.

**What the guest cannot reach**: bit 7 of either soft switch. The bit-7
mask (`printCharInternal`, following `imagewriter.cpp:1260-1263`) is
applied before the escape parser sees the byte, so `ESC D`/`ESC Z` can
only set bits 0-6. Left alone deliberately — neither bit 7 is wired to
anything here. A-8 is the "LF after CR" switch, which POM2 models with
`AutoFeed` above rather than the switch byte, and B-8 is unused
(`updateSwitch` reads the charset field, B-1 slash-zero, B-3 perforation
skip and B-6 eighth-data-bit).

**Paper handling**: `FF` ($0C) and a full page both eject onto the
completed stack; the FORM FEED button will not eject a blank sheet. The
stack is capped at `kMaxPages` (32) with older sheets rolled off and
counted in `droppedPageCount()` — a guest that form-feeds in a loop must
not exhaust host RAM. Page size = paper size (points/72) × page DPI;
Letter at the default 144 dpi is 1224×1584.

**The mechanism prints at its own speed.** The card hands bytes over at
bus speed — a `PRINT` loop spools a page in a millisecond of emulated
time — so `queueBytes()` parks them in the printer's input buffer and
`tick(dt)` releases them at the rate the head can actually lay them
down, driven by the host frame time (`ImGui::GetIO().DeltaTime`), not by
`emuCycles`: the paper keeps moving while the guest is paused, turbo'd or
rewound, exactly like the real desk. Speeds are Apple's published figures
(*ImageWriter II Owner's Manual*, "Specifications"): **250 cps draft**,
**45 cps NLQ**, both quoted at the 12 cpi default pitch, so the carriage
crosses `cps/12` inches per second. `byteCost()` charges per byte from
that: one character = `1/cps`; a bit-image byte = one dot column at the
active density on a unidirectional (half-rate) pass; `CR` = a direction
change in draft but the full return slew in NLQ (draft is bidirectional);
`LF` = `lineSpacing / 5 ips` of paper transport; `FF` = whatever is left
of the sheet. Escape-sequence bytes and other control codes are free —
they land in a register, not on paper. `Speed::Instant` restores the old
print-everything-this-frame behaviour.

**No byte may ever be unaffordable.** `tick` banks elapsed time and spends
it byte by byte, capped so a hidden window can't dump half a page at once
— but the cap has to leave room for the byte at the head of the queue. A
flat 1 s cap against a form feed that costs `(bottomMargin - curY)/5 ips`
= 2.2 s on a Letter sheet meant that byte was never affordable: the queue
stalled forever, BUSY stayed asserted, and the guest hung in its firmware
ACK loop. Print Shop froze on every page eject. The cap is now
`max(kMaxCredit, cost of the head byte)`, and a watchdog forces any byte
that has waited through anyway, logging it — a cost-model mistake must
degrade to "printed late", never to a hang. The watchdog's patience is
`max(kStallSeconds, 1.5 × the head byte's cost)`, not a flat 10 s: since
the credit cap already grows to the head cost, a byte that is merely
*slow* becomes affordable on its own, and a flat threshold cut a
legitimately long form feed short and logged a STALL for a printer that
was working correctly. Pinned by `imagewriter_smoke`
(`testNoUnaffordableByte`, `testCommandBoundsAndTabs` case 6).

**The credit cap bounds seconds, not work.** Those are different, and
conflating them was a freeze. Past `kMaxBacklog` (1 MiB) the mechanism
gives up on Draft/NLQ pacing — but it must catch up *across ticks*.
`queueBytes()` used to call `flushPending()` and print the whole backlog
synchronously, on the UI thread, from `pumpImageWriter()`: measured
852 ms for plain text and **301 s for a form-feed storm, in one frame**,
while audio and the CPU worker carried on — a hard freeze. `catchUp_` now
arms instead, and `tick()` drains a bounded slice: `kCatchUpBytes`
(16 KiB) **and** `kCatchUpSheets` (4), budgeted separately because an
eject copies a whole page raster (~1.9 MB at Letter/144) and so is orders
of magnitude dearer per byte than a glyph. Worst frame: ~14 ms, and a
1 MiB backlog clears in about a second. It stays armed until the queue is
*empty*, not merely back under the threshold — stopping at the threshold
would hand ~512 KiB back to the 250 cps model and spend half an hour of
wall clock on it. Past a hard ceiling (`kHardBacklog`, 4 MiB) the oldest
input is dropped and counted in `droppedInputBytes()`, the same rule the
page stack and the SSC tap spool already follow: a guest that sustainably
outruns even the catch-up rate must not grow the heap without bound.
Truncating a printout is bad; freezing the emulator is worse. Pinned by
`testBoundedCatchUp`.

**One printer, six possible feeds.** `pumpImageWriter()` arbitrates —
`PrinterCard` outranks `GrapplerCard`, which outranks a `grappler1` /
`pic` (`SourceKind::Parallel`); the parallel cards outrank the FujiNet
printer unit, which outranks a CCS 7710 (`SourceKind::Serial6850`), which
outranks the SSC tap. The policy lives in
`PrinterCoordinator::drainImageWriter`, and the coordinator keeps ONE drain
cursor. Everything hard about that is the handover,
so it lives in `printerFeedCursor()` (`PrinterFeedCursor.h`), header-only
and dependency-free so it can be pinned without an ImGui context. A
changed source re-seats the cursor at the new source's **current total**,
not at 0. Re-seating at 0 re-drained everything that source had ever
spooled: the SSC tap's spool outlives its source status (nothing clears
it), so a single frame with "Feed ImageWriter printer" unticked reprinted
the whole session on the next frame — and on a //c, where slot 1 is the
printer port and slot 2 the modem port and both are SSCs, unticking slot 1
handed the source to slot 2 at 0 and printed the entire modem transcript
onto paper. Adopting also means bytes spooled *while not the source* never
print, which is the physically right answer: the cable was out. Slot
Config lets a `PrinterCard` and a `Grappler+` coexist (different catalog
keys, so its duplicate check does not object) and the loser then feeds
nothing, so the panel's source line names it. Pinned by `testSpoolSeam`.

**Trace log.** A printout that comes out as noise is a protocol
disagreement, and the only way to see it is the byte stream, decoded.
`startTrace(path)` writes an interleaved hex dump (`RX`), completed
escape sequences with their parameters (`CMD`), bit-image setup (`GFX`),
page ejects (`PAGE`) and host events (`HOST` — queue depth, BUSY
transitions, watchdog stalls). Enable it from *Printer settings → Log the
printer stream to a file* (→ the per-user printouts directory) or set
`POM2_TRACE_PRINTER=1` (or `=<path>`) before launch to catch a printout
that happens during boot.

**The paper is continuous fanfold, not a cut sheet.** An ImageWriter II is
fed 9.5" pin-feed stock: the printable body plus a 0.5" tractor strip each
side, each strip perforated off along sprocket holes on 1/2" centres, and
each sheet joined to the next by a horizontal perforation. The panel draws
the strips, holes and perforations AROUND the page texture
(`ImageWriter_ImGui`, `ImDrawList`), never into it, so the page raster and
the "Save sheet as PNG" export stay pure printable area.

**And the panel shows it as one** *(2026-11-18)*: every sheet on the stack,
then the one in the printer, joined top to bottom in one scrolling view —
the right-hand scrollbar pulls the earlier pages back, where it used to move
within a single sheet. Only sheets in view hold a texture
(`ImageWriter_ImGui::sheetTexture`, trimmed to the visible ones plus a
couple; a completed sheet's key carries `droppedPageCount()`, the live
sheet's follows the raster revision). Follow scrolls to keep the print head
in view and is dropped by the wheel or a click on the scrollbar; the arrows
scroll a sheet to the top; with Follow off, the sheet the header names is
the one the view is on. A stored page from the history still takes the
canvas alone.

**"Follow" tracks the last inked sheet, not the sheet in the mechanism.**
After a form feed the sheet under the head is blank and the interesting
one is on the stack — following the blank one made a one-page job look
like it had printed nothing at all.

**BUSY closes the loop back to the guest — opt-in.** A stock ImageWriter II
buffers `kInputBufferBytes` (2 KB) and then stops acknowledging; the pump
pushes that state to the card with `GrapplerCard::setPrinterBusy()`, and
`ackEffective()` folds it into the status byte's bit 0. That is the bit
the genuine Grappler+ firmware spins on — **not** BUSY (bit 3):

```
$CD89  JSR $CDE1      ; read $C08n status
$CD8C  AND #$02       ; SELECT? no → give up
$CD93  AND #$01       ; ACK latch
$CD95  BEQ $CD89      ; spin until the printer acknowledges
```

so a guest printing a long job blocks in its firmware wait loop while the
paper catches up, instead of blasting a page into a host queue.

`MainWindow::printerBackPressure` gates it, **default off**
(`imagewriter_backpressure`). It is faithful — 5.2 s for Print Shop's
5 KB test page, minutes for a full card — but an emulator that stops
answering for minutes is indistinguishable from a hang, and the printout
paces itself identically either way. The status bar shows any print in
progress, and `(Apple II waiting)` when the handshake is holding the
guest. The
synthetic `PrinterCard`'s ROM never polls (its handler is `STA`/`RTS`), so
it is not throttled — its queue simply drains at printer speed.

**Rewind vs. paper (accepted design)**: the printer chain (card spools,
`ImageWriter::pending_`, the paper stack) lives entirely outside
`MachineSnapshot` — paper is a host-side artefact and deliberately does
not travel back in time. Consequence: rewinding across a print and
replaying re-executes the guest's print code, and the replayed bytes are
interpreted against whatever parser state the first pass left behind
(a rewind mid-`ESC G` data run makes replayed text land as dot columns).
The printout produced across a rewind is therefore best-effort; use the
panel's **Reset printer** to re-arm a clean parser. Spool growth is
bounded: the SSC tap trims its consumed prefix past 1 MiB (absolute
drain offsets, `SuperSerialCard.cpp`), and the mechanism force-drains
once `pending_` backlog passes 1 MiB (`ImageWriter::queueBytes`).

**Slot 3 on a //e is a trap** (and is one on real hardware too): the
internal 80-column firmware keeps `OURCH`/`OURCV` in the *slot-3* screen
holes (`$0578+3`, `$05F8+3`, …), which is exactly where printer firmware
keeps its column and line counters. A Grappler+ in slot 3 reads the
cursor position back as its line width and emits `CR LF` after every
character, plus a perforation skip every few. Slot Config warns; slots
1/2/4/5/7 print correctly (verified against the real 4 KB dump on both
`apple2p.rom` and `apple2e.rom`).

**Custom characters** *(2026-10-20)*, ImageWriter II only (Technical
Reference ch. 7): `ESC -` / `ESC +` (8- or 16-dot maximum, erases the set,
8-bit mode), `ESC I KEY WIDTH DATA… CTRL-D` (width `A`-`P` on wires 1-8,
`a`-`p` on 2-9), `ESC '` / `ESC *` (high ASCII by key − 128) / `ESC $`.
Kept across `ESC c`, lost at power-off; an undefined key prints its
standard character. The I, DMP and 8510A keep consuming these as no-ops.

**Not modelled**: `ESC ?` (send ID string — POM2 has no
printer→computer back-channel), and `CAN` ($18, "erase current line from
the print buffer", *Technical Reference* Miscellaneous table) — dots are
painted as they arrive, so there is no line buffer to erase.

**Corrected against the *ImageWriter II Technical Reference Manual* (bug
hunt #4).** Five commands had been decoded from the greg-kennedy port
rather than from the manual, and the manual disagreed with all five:

* **`US n`** feeds 1-15 blank lines and the count follows `US` *directly*
  (`n` = `'1'`…`'9'`, `':'`…`'?'`). POM2 read `US` + a command letter +
  a parameter, so only the byte pair `US '3'` did anything — and it then
  ate the following byte out of the text.
* **Tab stops** are numbered from the **left margin**, starting at 1,
  while **margins** are numbered from the paper edge, starting at 0
  ("a margin setting of 5 starts each line at the same position as a tab
  setting of 6"). POM2 had the `-1` on the margin and not on the tabs, so
  `ESC L` sat one column too far left and, once the margin moved right,
  every low-numbered tab landed behind the head and `HT` did nothing.
* **Perforation skip** is switch **B-3**, `ESC Z` enabling and `ESC D`
  disabling it, and it is **half an inch** top and bottom. POM2 had it on
  switch A bit 4 — which is A-5, *soft-select response* — with inverted
  polarity and a quarter inch, so the manual's own `ESC Z` example did
  nothing while `ESC D CTRL-P CTRL-@` (a driver restating a default)
  silently switched a margin on.
* **Proportional intercharacter spacing** (`ESC s n`) is measured in the
  pitch's own dot (144 dpi pica-proportional, 160 elite-proportional),
  not a fixed 1/120", and **`ESC m`** *inserts* dot spaces between two
  characters instead of setting a persistent pad.
* **`ESC v`** sets top-of-form to the current position; it was dropped.

On the Epson head, `ESC l` and `ESC Q` (margins) are now consumed with
their parameter, which is what the surrounding comment had always
claimed — until then the parameter byte printed as a glyph.

**Super Serial Card feed (the //c's real printer port).**
`SuperSerialCard::setPrinterTap(true)` mirrors every byte the ACIA
accepts for transmit (i.e. past the DTR gate — a byte the transmitter
drops never reaches the paper either) into a host-visible spool with the
exact `drainSpoolFrom` shape of the parallel cards, and
`pumpImageWriter()` consumes it as the lowest-ranked source, every other
feed outranking it (a IIe with both keeps parallel routing). The tap defaults ON for a card in printer mode (on a //c, for slot 1, the
port it hard-wires to the printer — a stock //c prints via `PR#1` with zero
configuration) and is persisted per slot as
`ssc_printer_tap_slotN`. Enabling that path surfaced a real firmware
gap: POM2's synthetic SSC ROM only initialised the ACIA in the Pascal
PINIT entry, so a plain `PR#n : PRINT` wrote the TDR with DTR
de-asserted and the 6551 (correctly, MAME `mos6551.cpp:317-321`)
dropped every byte. The PR#n/IN#n entries now program cmd=$0B first,
like the real SSC firmware's DIP-switch init.

**An armed tap is a device on the pins.** On a //c, `$C100` is *internal*
ROM: `PR#1` runs the machine's own printer-port firmware, not the card's
synthetic ROM, and that firmware gates every character on the 6551 status
register — it spins until `status & (DCD|TDRE)` reads "carrier present,
transmitter empty". DCD/DSR are active-low *device-present* pins, so the
status read reports them **inactive when nothing is attached** (MAME
`mos6551.cpp:37-39` inits `m_dsr(1), m_dcd(1)`; AppleWin
`SerialComms.cpp:864` returns `ST_DSR|ST_DCD`). "Nothing attached" is the
operative phrase: an ImageWriter cabled to the port *is* a DCE sitting
there, and a printer has no carrier to acquire. Answering those pins from
the telnet connection alone told the //c its printer was absent —
`PR#1` wedged the guest inside the firmware and not one byte reached the
spool, on all three //c profiles, with no workaround (nothing else is
pluggable on a machine with no slots). `deviceAttached()`
(= telnet peer **or** armed printer tap) is what the pins answer to.
Pinned by `iic_printer_port`.

The tap's spool is capped at 1 MiB and trims its oldest half when the
host falls behind — the drain cursor speaks absolute offsets
(`printerSpoolBase_ + index`) so trimming never desynchronises the
consumer. It now **warns once per session** when it fires: half a
megabyte out of the middle of a printout is silent data loss otherwise,
and all the paper shows is a job that stops mid-sentence.

**PDF export** (`ImageWriterPdf.h/.cpp`): "Save PDF" writes every
completed sheet (plus the sheet in the platen if printed on) as one
multi-page PDF. Each sheet embeds as an 8-bit `/Indexed /DeviceRGB`
image — the page raster already is exactly that — compressed with
`/FlateDecode` via stb's `stbi_zlib_compress` (in-repo for PNG; a zlib
stream is what FlateDecode consumes), so there is no new dependency.
`Page::dpi` records each sheet's raster density at eject time, so the
`/MediaBox` stays at true physical size even if the host changes the
printer DPI mid-session.

Pinned: `imagewriter_smoke` — paper geometry, glyph ink + bit-7 strip,
CR/LF + `ESC A/B` spacing, `ESC K` bands + subtractive overprint +
palette, `ESC G`/`ESC C` bit images, `ESC R` framing and the byte
odometer, form feed + page cap, RGBA export, the
`PrinterCard::drainSpoolFrom` streaming/resync seam, and the mechanism
pacing (draft/NLQ rates, `flushPending`, power-cycle drops the buffer).
`grappler_card_smoke` pins the BUSY → ACK handshake and the MAME
register/bank parity (see § Grappler+). `ssc_acia_smoke` pins the
printer tap and the PR#/IN# ACIA init; `imagewriter_pdf` pins the PDF
serialiser (xref byte accounting, per-sheet MediaBox, Flate round-trip).
`iic_printer_port` pins the //c route end-to-end — the DCD/DSR
device-present contract, the firmware's status wait-loop shape, and a real
DOS 3.3 boot where `PR#1` + `PRINT` land bytes in the spool on all three
//c ROMs (ROM/disk gated: skips when the user-provided media is absent).
`ssc_acia_smoke` alone could not catch the //c hang — it drives the tap
through the *card's* synthetic `PR#n` ROM, which only checks TDRE and is
blind to DCD.

**Bug hunt #10 (2026-09-08), four ESC/P and switch fixes.** `ESC p n` had no
case (the parameter printed as a glyph, proportional never engaged —
`kEscPProportional` was dead data); `ESC ! n` now clears and sets italic
(bit 6) and proportional (bit 1) too, gated on the head's capability; `ESC (
nnn,` keeps following its chain once the 32-stop rack is full instead of
printing the remaining stops as text; and a bare CR feeds exactly once when
soft switch A-8 is closed — A-8 and the AutoFeed detector are the same
switch modelled twice and they stacked (reachable: B-6 opened by `ESC Z`,
then `ESC D $80`). Pinned in `imagewriter_smoke`.

### Mouse Card

**The absolute cursor sync waits for its push to be drained** *(2026-09-08,
A2FILECMD)*. The UI's closed-loop drive projects the host pointer onto the
firmware clamp window and pushes `target − iX`; the card applies it on the
CPU thread, once per host generation (`pollHostInput`), so a correction
computed while a push is still in flight would stack on it and overshoot.
The card's `DebugSnapshot` carries `hostDrained` (`hostGen == lastHostGen_`),
the coordinator copies it, and `pom2::mousesync::absoluteDelta`
(`MouseSync.h`, GLFW-free) answers Push / Skip / NotApplicable — Skip while a
push is in flight, so the loop is a proper sample-and-hold. Pinned by
`mouse_sync_policy`.

Verbatim port of MAME `bus/a2bus/mouse.cpp`. Pieces:
- **M68705P3** MCU (Apple 341-0269, 2 KB mask ROM). Paced at **½ the CPU
  clock** from `advanceCycles()` via fractional accumulator: the 2 043 600 Hz
  crystal is divided by 4 inside the 68705, so it retires 510 900 machine
  cycles a second. It ran at 2× until 2026-09-17 — four times too fast, and
  the VBL-mode interrupt fired at 240 Hz. `mouse_card_smoke` now measures
  that interrupt (59.8 Hz) with the real ROMs.
- **MC6821** PIA — bus side at `$C0n0-$C0n3`.
- **8516 EPROM** — 2 KB slot ROM (Apple 341-0270-c), bank-switched
  into `$Cn00-$CnFF` via PIA PortB bits 1-3 (`bank = (PortB & 0x0E)
  << 7`).

PIA ↔ MCU bridge:
```
PIA PortA  ↔ MCU PortA            (bidir, pull-ups)
PIA PB4-7  ↔ MCU PC0-3
PIA PB1-3  → EPROM A8-10          (bank select)
MCU PB6    → slot IRQ (active low; cached, transitions only)
MCU PB7    ← mouse button (active low)
MCU PB0=X dir, PB1=X gate, PB2=Y dir, PB3=Y gate (quadrature)
```
POM2 labels X pair `X0/X1` lower-bit-first (X0=PB0=dir, X1=PB1=gate);
MAME's `mouse.cpp` uses opposite digits (X1=0x01=dir, X0=0x02=gate).
Same bits, same behaviour — only label differs; Y labels match MAME.
`updateAxis` line-for-line MAME `update_axis<>`.

**The MCU timer comes from the EPROM's MOR byte, not from a constant**
*(corrected 2026-09-07)*. A 68705 latches its Mask Option Register at
`$0784` on start (`m68705.cpp:465-476` `device_start` +
`:765-768 get_mask_options`): with `MOR_TOPT` (`$40`) set, MAME takes the
**TIMER_MOR** path — the prescaler divisor is `MOR & MOR_PS`, a TCR write
can no longer reprogram source or divisor (`tcr_w`, `m68705.cpp:994-1015`,
only forces TIE), and `tcr_r` returns with `TCR_PSC` **set** (`m68705.h:86`).
The Apple mouse dump's MOR is `$40` — TOPT set, PS = 0, so the prescaler
divides by **one** — not the TIMER_PGM path at ÷128 (the firmware only
ever touches TCR bits 6 and 7). `configureTimerFromMor()`
(`M68705P3.cpp:126`) reads the byte, and `run()` returns
`cycles - icount` (`:960`) so the 11-cycle interrupt vector charge is
billed. `m68705_decode_smoke` measures the period between two `$07F8`
vectors and pins the two answers apart (256 vs 32768 MCU cycles).
History: CHANGELOG 2026-09-07.

**Three MC6821 control-line rules** *(2026-09-07, `6821pia.cpp`)*. All
three are handshake behaviour the mouse firmware happens not to depend on,
fixed because the port claims to be verbatim: `port_b_r` restores CB2 when
the B-side interrupt is pending and CB2 is in the right mode
(`MC6821.cpp:157-158`, `6821pia.cpp:444-451`); the B-side strobe in
`port_b_w`/`control_b_w` is no longer gated on `c2_output` (`:223-228`,
`6821pia.cpp:689-706`); and `port_a_r`'s strobe is guarded by
`if (out_ca2)` (`:132-135`) because `setOutCa2` has no change guard of its
own. Pinned by `mc6821_smoke`.

Host routing: `MainWindow::onMouseMove/onMouseButton` →
`setHostMouse(rawX, rawY, button)` (clipped to screen rect). MCU
computes deltas via 8-bit subtraction with wrap; POM2 emits **at most
one quadrature edge per axis per MCU PortB read** (matches MAME
`m_last`/`m_count`).

**Put it in slot 4, not slot 3.** On a //e with `SLOTC3ROM` off (the
reset default) the motherboard owns `$C300-$C3FF` and slot 3's I/O
SELECT never asserts, so a card there has no `$Cs00` page at all —
`Memory.cpp` models this exactly and `iie_memory_smoke` pins it.
Software finds the mouse by scanning slots for the Apple signature
(`$Cn05=$38`, `$Cn07=$18`, `$Cn0B=$01`, `$Cn0C=$20`); measured with the
same card and ROM, slot 3 reads `00 00 00 00` and slot 4 reads
`38 18 01 20`. **French mouse software often does not scan at all**:
Extasie reads the entry-point table at `$C412+` and calls the firmware by
self-modified `JSR $C4xx` (DET `$75FA/$7639`) — slot 4 or nothing, which is
why slot 4 is the fresh-install default and Slot Config warns on any other
(`tests/extasie_mouse_probe.cpp` is the reproduction). So A2DeskTop / MousePaint / MultiScribe find the
80-column firmware where the signature should be, decide there is no
mouse and run keyboard-only. Real hardware is identical — Apple sold the
mouse for slot 4. The same window kills anything else that needs it: a
Mockingboard addresses its VIAs through `$Cs00`
(`MockingboardCard::slotRomRead`) and goes silent in slot 3; a card that
only uses its `$C0nX` soft switches is unaffected. Slot Config flags it
inline on the row, seeded from the live config so an existing setup is
marked as soon as the panel opens.

#### Pointer capture ("mouse grab") — `MouseGrab.h`

Every mouse POM2 models (the MAME and AppleWin cards, the //c IOU mouse) is
a **relative** quadrature device, so uncaptured the host
pointer hits the edge of the screen widget long before the guest cursor
reaches the edge of its firmware clamp window — every further delta is
dropped and the guest cursor can end up unable to reach a menu bar.
Capturing fixes it at the source: `GLFW_CURSOR_DISABLED` hides the OS
cursor and unbounds the reported position, so deltas keep flowing
forever. `glfwSetInputMode(GLFW_RAW_MOUSE_MOTION)` rides along on native
(the desktop's acceleration curve is tuned for a screen-sized target;
the browser's pointer lock already delivers raw `movementX/Y`).

- **In**: `Ctrl+Alt+G`, a **middle click**, View ▸ Capture mouse, or
  `view.mousegrab` in the palette. A **left click never captures**: the
  guest cursor is not under the host pointer, so a capturing click would
  have to be swallowed, and an ordinary click would both vanish and change
  what every later click meant. Stale `mouse_click_to_grab` keys in an
  existing `state.cfg` are simply never read.
- **Out**: `Ctrl+Alt+G` (in the unconditional key set in `main.cpp`, and
  tested in `onKey` above the Ctrl-letter path that would inject $07),
  **middle click**, window focus loss (`glfw_window_focus_callback`),
  **leaving kiosk for the windowed GUI** (`setKioskModeRuntime`, first
  thing in the else branch — kiosk is where a captured pointer costs
  nothing, the GUI is where it costs the user their menus and panels;
  doing it before the monitor change also keeps a `GLFW_CURSOR_DISABLED`
  pointer out of the full-screen → windowed transition the OS re-warps
  it across), or the card going away (`render()` releases when
  `mouseCoordinator_->capture().plugged()` is false, outside kiosk, which covers slot config / profile switch /
  snapshot restore at once). **Entering** kiosk deliberately leaves the
  grab alone — a full-screen game wants the mouse.
  `shouldToggleGrab` refuses to *capture* without a card, and under the
  3D voxel view where middle-drag pans the camera — but it never refuses
  to *release*: an escape hatch any state can block is not one.
- **Nothing is drawn on the emulated screen.** Capture is reachable only by
  the same two gestures that leave it, so whoever is captured already knows
  the way out. The indicator is the status bar's `GRAB` chip, with the way
  out spelled out beside it for 30 s (`mouseGrabHintUntil_`).
- **While captured**: `ImGuiConfigFlags_NoMouse` — io.MousePos tracks the
  virtual cursor and would hover panels the user can't see. The GLFW
  backend skips its own cursor-shape updates under `GLFW_CURSOR_DISABLED`
  (`ImGui_ImplGlfw_UpdateMouseCursor`), so the two never fight over the
  input mode. The AppleWin **absolute closed-loop sync is off** (a virtual
  position projects onto nothing) — capture is always the relative path.
  Both edges reset `mouseInited` + the sub-pixel accumulators, and leaving
  clears a held button so the guest can't be stranded with one down.

A grab is host-side only, like kiosk: the machine never sees it, so
nothing about it is snapshotted. The policy itself lives in
`MouseGrab.h` — GLFW-free, so `mouse_grab_policy` pins it with no
windowing stack; `MainWindow_Input.cpp` static_asserts its mirrored
GLFW tokens against the real header.

**ROM gating**: BOTH ROMs required. Slot-config UI greys entry when
missing; `SlotCardFactory` refuses with a "ROMs missing" status.
Defaults: `roms/mouse_341-0270-c.bin` + `roms/mouse_341-0269.bin`.

**Not modelled** (firmware-invisible): PAL16R4 chip-select sequencer
U2A, PIA PortB bit 0 sync latch, motion clamping (MCU does it).
Pinned: `mouse_card_smoke`, `mouse_card_quadrature_smoke`, and
`mouse_card_axis_parity` — the latter boots **real firmware**
(both ROMs) on a full M6502+Memory, drives ProDOS
`InitMouse/SetMouse/ReadMouse` from a stub, asserts identical host
ramp moves X and Y equally (caught X==Y==800 for a +800 px ramp).

#### Native //c IOU mouse — `IIcMouse` (`iicmouse`)

The //c family defaults to the motherboard IOU implementation. The original
system ROM executes unchanged; no AppleMouse II EPROM, 68705, PIA or ROM
patch is involved. The software entry table and screen holes are at port 4
on //c and port 7 on //c+. POM2 registers the IOU at scheduler slot 4 for
lifecycle and IRQ ownership on both machines; that internal owner supplies
no `$C400` ROM and no `$C0C0` device registers. Thus the //c+'s original
`$C400` disk firmware remains visible and its RGB adapter can keep slot 7.

`Memory` forwards the native IOU switches: `$C015/$C017` release the shared
mouse IRQ while retaining X/Y latches, `$C048` clears both latches,
`$C040/$C042/$C043` read enable/edge selection, and `$C063/$C066/$C067`
(with their `$+8` aliases) expose button and direction. `$C058/$C059` and
`$C05C-$C05F` affect the mouse only with IOUDIS clear. VBL retains its
independent mask, latch and CPU IRQ source.

Input sampling follows MAME `apple2e.cpp::update_iic_mouse` and
`apple2_interrupt`: one queued X0/Y0 transition per 65 CPU cycles, with
opposite Y direction polarity and selectable interrupt edges. This is a
register/edge model (LLE/L1), not a transistor-level model. The native ROM
counts the selected edge once per complete two-transition period. Host
input never writes guest cursor coordinates. Memory's snapshot trailer
includes the IOU latches, queued transitions, sampling phase and IRQ level;
host position/button stay live across restore.

Pinned by `iic_mouse_lle` (16 KB //c, 32 KB //c, //c+ and PAL), including
original ROM bytes, input, IRQ acknowledgement, reset and snapshot replay.
`MouseCoordinator` and `/mouse` route to the native circuit and report its
actual firmware port. 816Paint HGR also boots and draws on a test copy of
A2DeskTop-GIST using this path.

#### AppleWin HLE variant — `MouseCardAppleWin` (card key `mouseaw`)

Alternative implementation, verbatim from AppleWin
`source/MouseInterface.cpp` (CMouseInterface). Same SlotPeripheral,
same `setHostMouse(rawX,rawY,button)` UI plumbing, **same slot
EPROM** (`mouse_341-0270-c.bin`) — but **no MCU mask ROM**: the
68705P3 side is a C++ command-byte state machine. Plug as
`"mouseaw"`; mutually exclusive with MAME `"mouse"`.

When explicitly constructing `mouseaw` on //c-class profiles,
`SlotCardFactory` enables `setIicHost`: this card
already substitutes for the on-board IOU firmware through the `$C400`
ROM window. The 341-0270-C INITMOUSE calibration at EPROM `$0226` waits
for the IIe's live VBLBAR signal. The //c's `$C019` is instead latched
VBLINT, so 816Paint and DeskTop hung at `$C42B`. For that identified
instruction sequence only, bank-2 reads expose `JMP $Cn35` over the first
three bytes, skipping the wait and retaining the rest of INITMOUSE.
The HLE MCU uses `setVblCycles` and needs no beam calibration. The original
ROM array/file and the motherboard's VBLINT semantics are preserved.
`iic_mouse_firmware` exercises the production factory and real firmware
on IIe, //c ROM 0/255, //c+ and PAL, with mouse input and VBLINT pending
across INITMOUSE.

Protocol (mirrored from AppleWin `OnCommand`/`OnWrite` — opcodes are
high nibble of first command byte):
```
$00 MOUSE_SET     1 B   set mode (MOUSE_ON / INT_VBL / INT_BUTTON / INT_MOVEMENT)
$10 MOUSE_READ    6 B   reply Xlo, Xhi, Ylo, Yhi, status
$20 MOUSE_SERV    2 B   pending-IRQ source + CpuIrqDeassert
$30 MOUSE_CLEAR   1 B   wipe position + state
$40 MOUSE_POS     5 B   set absolute position (X16, Y16)
$50 MOUSE_INIT    3 B   clamp 0..1023, position = 0, canned $FF reply
$60 MOUSE_CLAMP   5 B   set X or Y clamp window (cmd byte bit 0 = axis)
$70 MOUSE_HOME    1 B   re-home to (iMinX, iMinY) — the top-left of the
                        CLAMPING window, per Apple's HOMEMOUSE, not (0,0).
                        The one deliberate deviation from AppleWin here
                        (`MouseCardAppleWin.cpp:471-483`); the two agree only
                        while the clamp is still the power-on 0..1023.
$90 MOUSE_TIME    1..4 B no-op
```

PIA Port B as 2-line handshake (AppleWin `On6821_B`): BIT5 (PB5) =
write-strobe (firmware → "MCU"), BIT4 (PB4) = read-strobe. BIT6/BIT7
driven back to firmware for poll loops. BIT1..BIT3 still
slot-ROM bank-select (`bank = (by6821B << 7) & 0x0700`).

VBL interrupt: `OnMouseEvent(true)` fires once per frame
(`setVblCycles`: 17030 = 262 × 65 NTSC, 20280 = 312 × 65 PAL) **on the
beam's VBL edge** — scanline 192 of the frame `Memory` places with
`cycleCounter % frameCycles`, read through `SlotBus::cycleCounterRef`
(one load + two compares per `advanceCycles`; the division runs once a
frame in `serviceVbl`). Until 2026-09-29 it counted from the card's
`onReset`, so the interrupt landed on a random scanline that moved on
every Ctrl-Reset; AppleWin raises it from its video VBL hook. Reset,
plug, `setVblCycles` and a snapshot restore only mark it unphased —
the next tick re-derives the edge from the clock, and a clock jump
never fires a spurious VBL. (The MAME-port `mouse` card is different by
design: its VBL is the 68705's own timer, phased by the firmware's
INITMOUSE VBLBAR calibration as on the real card.) Host-input poll
(`pollHostInput`) drains atomic shadow each `advanceCycles` so
movement/button changes raise IRQ immediately when mode bits allow.
`CpuIrqAssert(IS_MOUSE)` → `assertIrq(true)`; `CpuIrqDeassert` (in
MOUSE_SERV) → `assertIrq(false)`.

Pinned: `mouse_card_applewin_smoke` — slot-ROM bank-select round
trip, size/missing-file rejection, BIT5 strobe → `OnCommand`
(MOUSE_INIT writes canned $FF to PRA), and `test_vbl_irq_locked_to_beam`
(first VBL IRQ on line 192 ±1 after a reset or restore at seven beam
phases, NTSC and PAL, cross-checked against `$C019`).

Why ship both? `mouse` (MAME) is preferred — it boots verbatim Apple
ROMs. But the MCU mask ROM (`mouse_341-0269.bin`) is not always
available; `mouseaw` lets users with just the slot EPROM get a
working mouse.

### Joystick / paddles

**Empty game port and Shift-key mods** *(2026-10-31)*. `game_port_connected`
(default on) off = nothing plugged in: every paddle reads 255 (the 558
never times out on an open pot) and a ][ / ][+'s PB0/PB1 read pressed —
their pull-downs are in the controller, the //e moved them to the board
(MAME `apple2.cpp` c060_r, `apple2e.cpp` `!is_device_connected()`). The
][+ Shift-key mods are MAME's three wirings (`keyboard_shift_key_mod_ii`):
SW2 = Shift, PADDL2/3 = Shift/Ctrl (Zardax, the "lewis" Monitor), SW0/1 =
Shift/Ctrl (Format-II, Sandy's) — every wire active low (`a2kbd.h`). The
//e keeps its own SW2 setting. All in `PaddleInputs.h`, on the slow $C06x
path; pinned by `input_io_smoke`.

`JoystickInput` polls all 16 GLFW slots each UI frame (hot-plug).
Each paddle reads a **source** (`Binding::source`, keys
`joystick_source_pdl0..3`, codes `JoystickInput::Source`): none, stick 1/2
X/Y, L2/R2 or raw host axis 0..7. The default is stick 1 → PADL(0/1), the
Apple II joystick, and stick 2 → PADL(2/3).

- **Mapped pads** (GLFW / SDL DB, or the browser's `standard` layout): stick
  1/2 and the triggers come from the mapping. Browser L2/R2 are analog
  buttons 6/7 rescaled to −1..+1.
- **Unmapped pads:** `resolveRawSticks` takes the first four raw axes that
  do not rest low as the two sticks, and the first two that do as L2/R2. A
  pad's first sample (`seedRestingAxes`) is its rest position, and an axis
  at < −0.75 then is a trigger.

The panel's **Detect** picks the raw axis that moves furthest (> 0.5) from
where it sat when the button was clicked. Inversion is per paddle, and each
pair passes through the same deadzone/square-gate transform. **Paddle RC**
lives in `PaddleInputs.h` (Memory keeps only the call): `$C064-$C067` read
`0x80` while the stock cycles since the `$C070` strobe are below
`pulseCycles(value) = value × 11 + 2`. The 11 is the Monitor's PREAD loop
(one count per pass, ~10.78 µs — MAME's 10 800 ns to three figures), the
+2 is Sather's `+ 100` Ω floor; elapsed time is in STOCK cycles
(`Memory::stockCyclesBetween`) because the 558 is an RC timer, so an
accelerator does not make the paddles read low.

**Square gate (`applySquareGate`, default on, key `joystick_square_gate`).**
A modern analog stick rides in a *round* gate: a full diagonal only reaches
(~0.707, ~0.707), so both paddles top out near 217/255 at once and the four
extreme corners are physically unreachable. The original Apple II stick rode a
*square* gate, so the corners (full X **and** full Y = 255/255) were reachable —
which some titles need (e.g. Wings of Fury's take-off). The whole pipeline is
the pure static `stickToPaddles()` (`paddleValue()` just reads the hardware
and routes through it): **invert** → **rescaled radial deadzone** (kill by
magnitude — per-axis would notch the diagonals — then remap [dz..1] → [0..1]
along the ray so the reading is continuous across the engage threshold; a
hard cutoff stepped ~12 counts) → **axis-snap notch** (zero the small axis
while it sits under `dz × |dominant|`, so 5 % cross-axis drift during a full
single-axis push reads 128 instead of ~134, while diagonals — comparable
components — are never notched) → **square gate**: scale the vector out along
its own ray until its largest component hits the square edge,
`s = mag / max(|x|,|y|)`, mapping the inscribed circle onto the full square
(45° → (1,1)) while leaving pure-axis directions untouched (`s = 1`) →
`axisToPaddle01` ([-1..1] → 0..255, center 128). Toggle in the Joystick
panel. Pinned by `joystick_square_gate` (gate + mapping + the full
composition: deadzone-edge continuity, drift suppression, gate-off, invert).

**In-game gamepad mapping (`JoystickInput::GamepadPlay`).** When the bound
pad has a standard GLFW/SDL gamepad mapping (`play().valid`), the analog
stick stays the Apple II paddles and the digital controls route as:
**Circle → PB0, Cross → PB1** (`setPaddleButton`), **Square → SPACE,
Triangle → RETURN** (one `queueKey` per press), **D-pad → Apple II arrow
codes** (←$08 →$15 ↑$0B ↓$0A) with //e-style auto-repeat (350 ms, then
~16/s). Raw (unmapped) pads fall back to buttons 0/1/2 → PB0/1/2 only.
Suppressed while the kiosk menu is open (+ swallow latch across the close —
see § Host control).

**Mouse buttons as paddle buttons (issue #26, `MousePaddleButtons.h`).**
The host mouse buttons press PB0-PB2 for a desk with no game controller.
Settings: `mouse_paddle_buttons` = `off` | `auto` | `on` (default **auto**,
an unknown value reads as auto so a hand-edit typo cannot take the feature
away) and `mouse_paddle_button_pb0..2` = `none` | `left` | `right` |
`middle` (default left / right / none). UI: Machine ▸ Mouse buttons = fire
buttons, and the same controls in the Joystick panel, with the live verdict
(`inactiveReason`). The policy is GLFW-free and pinned by
`mouse_paddle_buttons`; `MainWindow::pollJoystickAndPushToMemory` only
gathers the facts and ORs the result into the frame's one
`setPaddleButton` write per button.

- **The game-port side, not `AppleKeyLatch`.** PB0/PB1 are the Apple keys'
  wire on a //e, but the mouse stands in for a *controller's* fire button:
  through `setPaddleButton` it reaches a ][ / ][+ (which has no Apple keys,
  so `button0(iiPlus)` ignores that side), obeys `game_port_connected`, and
  can carry PB2, which has no Apple key. The frame's single write is the OR
  of pad + keyboard joystick + mouse, so no source can release another — the
  property `AppleKeyLatch.h` exists for holds by construction.
- **When.** `On`, or `Auto` with no bound pad *present*
  (`binding().hostIdx` and its `DeviceState::present`) — or with "Mouse
  drives paddles 0/1" on, where the mouse is the paddle (INPUT-003 always
  gave its buttons; `auto` keeps that). Never while the pointer is captured
  (the clicks are the Mouse Card's, `MouseGrab.h`), never while the **guest
  has switched a mouse on** (the AppleWin HLE card's mode register, else the
  MODE screen hole `$07F8+slot` bit 0, `MouseCoordinator::capture`), never
  while the kiosk menu or SNES MAX owns the port. The guest-mouse rule is the
  one that matters on a //e: a mouse program reads Open-Apple+click as a
  modified click, so pressing PB0 on every click would modify every click —
  while a paddle game, which never turns the mouse on, gets the buttons with
  the default map's Mouse Card still in slot 4. A Mouse Card merely plugged
  is therefore not a reason to step aside. (The MODE hole is ordinary text
  RAM: a program that fills `$07F8+slot` with an odd byte without using a
  mouse switches the feature off in `auto` and `on` alike — the safe
  direction; the AppleWin card, the default, reads its own register.)
- **Where a press begins.** A press counts only if the pointer was on the
  Apple II screen at the press edge, by ImGui's z-order-aware hover (never a
  rect test, `MouseGrab.h`), so a click on a panel, a menu drawn over the
  screen or a drag from a panel onto the screen is not fire. It then stays
  down until released even off the screen (under "Mouse drives paddles" the
  pointer runs past the edge to hold the knob at its stop). If the feature
  turns off mid-press the press is dropped and needs a new one.
- **Middle button.** It is the capture toggle whenever a Mouse Card is
  plugged and pans the 3D voxel view; those jobs win, so a middle mapping is
  inert there (the menu says so) rather than firing PB-n and capturing on
  the same click. Without a Mouse Card it works as mapped. Defaults leave
  PB2 unmapped: it is the //e Shift-key mod's wire and a pad's third button,
  with `button_[2]`'s grounding convention (`PaddleInputs.h`).
- **A latent bug this fixed.** `renderFrame` clears `screenHovered_` before
  the game-port poll and `renderScreenWindow` sets it after, so the poll
  always read false and INPUT-003's left/right = PB0/PB1 (2026-10-24) never
  pressed anything. The poll now reads `screenHoveredLastFrame_`, saved just
  before the clear.

The browser build takes the same path: ImGui's mouse state and the screen
hover are the same there, and nothing here calls a GLFW entry point.

## UI (ImGui)

`MainWindow` — menu bar + screen + emulation panel + on-demand
panels. Owns the screen GL texture. The slot-6 Disk II comes from the
default slot map (`kDefaultCards[]`), with or without `roms/disk2.rom` —
without it the card boots with POM2's own PROM. F9 (screenshot), F11 (soft reset), F12
(hard reset) routed unconditionally even when ImGui has focus.

### Slot Configuration: two interaction models, made visible

`MainWindow_Slots.cpp`. Slot Configuration is **staged** (edit combos, then
Apply / Revert, where Apply restarts the emulator); the media window
(Devices → Internal Disks & Media) is **immediate** (Mount / Insert / Eject
act at once). Each window runs ONE model, which is what makes Apply /
Revert unambiguous. Each changed slot row gets an accent dot whose tooltip
names the card currently plugged; a badge reads "N staged change(s) — not
applied yet"; **Apply is disabled when nothing is staged** (a button that
restarts the machine should never be a reflex no-op) and its label counts
the changes; Revert is disabled when clean, and its tooltip says it does not
touch mounted media. History: CHANGELOG.

`pending` counts only user-editable slots — the rows force-feed the draft with
the profile's built-in cards, so those can never register as pending.

Since 2026-09-12 the assignment window is not a list of seven slots at all —
it is built from the machine's own connector inventory, so a //c shows named
ports and no slot rows. See
[§ The connector inventory](#the-connector-inventory-slotconnectorsh-2026-09-12).

**Slot numbers lead their control.** `LabelText` / `BeginCombo` put their label
on the right, so the panel read "(empty) v  Slot 1" — the number, which is
exactly what the eye scans down, trailed its own control. Rows now emit the
label, `SameLine(gutter)`, then a full-width `##`-id combo. The gutter was
measured off the string "AUX slot"; since the window is built from the
machine's connector inventory (2026-09-12) it is measured off **the widest
label this machine actually shows**, so "Serial port 1 (printer, DIN-5)" does
not collide with its control on a //c while "Slot 1" keeps a tight gutter on a
//e. Either way it survives the UI zoom, being measured and not a constant.

**There are no columns.** The assignment child is a plain
`ImGuiChildFlags_Borders` child sized `ImVec2(0, 0)` and fills whatever
width it is given, docked or not. History: CHANGELOG 2026-07-28.

**Card shortcut menus** *(2026-11-28)*. **Devices ▸ Z80 / CP/M cards** and the
graphics-card palette rows (`MainWindow_CardShortcuts.cpp`) are shortcuts onto
the same slot plan, with palette rows `gfx.…` / `z80.…`. The Display ▸ Graphics
card submenu they started with was removed on 2026-11-29 (owner: not useful);
its palette rows stay. Before them, a
Video-7 on a //e took six clicks in three windows: Slot Configuration's slot-7
combo, then its model combo (shown only once the slot holds the Chat Mauve),
then Apply, then Display ▸ RGB card. Two rules keep the menus from becoming a
second configuration:
- **One policy, GLFW- and ImGui-free:** `CardShortcutMenu.h` (`card_shortcut_menu`).
  It decides what each profile is offered and why a choice is greyed, using
  the picker's and `resolve()`'s own rules. The test checks the menu against
  `resolve()` itself: every plug the menu offers must survive a rebuild. It also
  picks the slot: home slot first, then 7 down to 1. A built-in slot is never
  offered, nor slot 3 on a //e (the panel flags that slot red), and a card with
  allowed slots gets only those (ALS 4/7, SoftCard II 4, Videoterm and RVB
  Graph 3/7). When those slots are full, the click is `AskSlot`: a modal lists
  each candidate slot with the card that holds it. Staged Slot Config edits make
  any plug ask first, because the rebuild discards them.
- **One transaction:** a plug calls `MainWindow::applySlotChanges`, which is
  the Apply button's body moved out of the callback (persist the user-editable
  keys, rebuild, put every key back exactly on a refusal). A different model
  on an already-plugged Chat Mauve is switched live instead, through the Le
  Chat Mauve panel's `applyChatMauve` path. The Premium SoftCard //e keeps
  `applyFirmwareToggle`, and moved from "Accelerators & AUX slot" (now
  "Accelerators") into the Z80 menu. Picking an RGB card switches to the RGB
  monitor and remembers the pipeline it replaced; unplugging the card from the
  menu restores that pipeline. The Card Monitor switch has one setter,
  `setCardMonitorSwitch`, shared by the panel's radios and the menu.

### Panel registry (`PanelCatalog.h`, `PanelRegistry.*`, `MainWindow_Panels.cpp`)

The UI's god-object problem is not that `MainWindow.cpp` is long. It is that
a panel used to be described in **six** places at once, none of which could be
checked against the others:

| The list | Where it lived | Rows |
|---|---|---|
| load its visibility | `MainWindow.cpp` ctor | 32 |
| save its visibility | `~MainWindow` | 32 |
| offer it in the palette | `renderCommandPalette` | 38 |
| dispatch that command | `runCommand` | 38 |
| its menu row (label, tip, greyed-when) | 6 different menus | 37 |
| hide it on the browser build | the WASM chrome-light block | 28 |

Splitting the file into `MainWindow_<Area>.cpp` moves those rows around; it
does not remove one of them. They had already drifted, in ways that were
invisible precisely because nothing held them together:

* **Seven panels had no settings key at all.** The palette opened them and
  they were gone next launch — including the Debugger and the memory viewer.
  Nothing recorded whether that was a decision.
* **The WASM chrome-light block named 28 panels**, so every panel added after
  it was written stayed open on the browser build. A list that can only rot.
* **The Help menu attached ROM Status's tooltip to Abstraction Levels** (two
  `IsItemHovered` blocks after the same `MenuItem`), so one row showed the
  other's tip and one showed none.
* The palette and the menus carried **different labels for the same window**
  ("Disk II drive" vs "Disk II (slot 6)").

**`PanelCatalog.h` is now the one list**: 38 rows when it landed, 40 today, of `{id, title, menu group,
settings key, shortcut, tooltip}`. `PanelRegistry` binds each row to the `bool`
that holds its visibility, plus two optional runtime bits — an availability
predicate (`smartPortCard != nullptr` greys the row) and a dynamic title (the
label that carries a slot number). `MainWindow_Panels.cpp` holds that binding
table and the functions the rest of the UI is derived from:

```
show(PanelId::Debugger)                     // was `bool showDebugger`, ×38
panelMenuGroup(PanelGroup::DevStorage)      // a whole menu section
panelMenuItem(PanelId::Crt)                 // one row, anywhere
forEachPanelCommand(add)                    // the palette's Panel category
runPanelCommand(id)                         // its dispatch
loadPanelVisibility() / savePanelVisibility()
renderPanels(delta)                         // was 43 renderXxxWindow() calls
hideAllPanels()                             // the WASM chrome-light
```

The Devices menu went from 157 lines of hand-written rows to eight: four
`SeparatorText` headers and four `panelMenuGroup` calls. `MainWindow.cpp` lost
**312 lines** net and, more to the point, stopped being where panel *facts*
live. Adding a panel is a catalog row plus a `bind` line; forgetting the bind
is caught at startup by `PanelRegistry::undrawn()`, which logs the panel by
name instead of leaving a menu row that toggles nothing.

**Order comes from the catalog, not from bind order.** Menus, palette and the
settings file all iterate the registry, so a sequence that depended on when a
binding happened would reshuffle the user's menus whenever an unrelated
binding moved. `bind()` inserts in catalog position; `panel_registry` pins it.

**The storage moved in too** (same day, second pass). `MainWindow` no longer
has 38 `bool showXxx` members: visibility is one `std::array<bool,
PanelId::Count>` in the registry, reached as `show(PanelId::Debugger)` — a
`bool&`, so the ~92 call sites that read or took the address of a member
changed name and nothing else. `PanelId` is a plain enum; correspondence with
the catalog is by an explicit field in each row, not by position, and
`panelCatalogIsComplete()` is a `static_assert` that every enumerator has
exactly one row. A forgotten row, a duplicate, or a copy-pasted enumerator is
a build failure rather than a menu entry that toggles the wrong window.

Fresh-install visibility moved with it: `defaultOpen` in the catalog replaced
three `= true` member initialisers three hundred lines apart in the header.

**And the render block became a loop.** `MainWindow::render` had ~43 calls —
some gated by the caller, most gating themselves, in the order somebody
happened to add them in. They are now `renderPanels(delta)` → `drawAll()`,
which walks the catalog and calls each panel's `draw` while it is visible.
What stayed behind is the code that is *not* a panel: the modal file dialogs,
`pumpImageWriter()` (a side effect that must run whether or not its window is
open), the About box, the status bar, and the palette overlay, which must
still be last so it draws above everything.

One panel is drawn **while closed**, and the exception earns its flag: the
//e keyboard latches Open-Apple / Solid-Apple, and a latch that outlives the
window showing it as down is a key the guest holds forever with nothing left
to release it. `Runtime::drawAlways` keeps `renderKeyboardPanel` called every
frame so it can act on the close edge, exactly as it did when the call was
unconditional. `panel_registry` pins that, because it is the kind of thing a
loop silently eats.

**What is left.** Nothing. Adding a panel is a catalog row, a `draw` line,
and — only if it sits behind a card — a `bind` for its label and availability.
The panel *bodies* moved into their own translation units on 2026-08-28
(see below); it was a move rather than a rewrite, exactly because nothing
outside a body refers to it.

### The MainWindow family

`MainWindow.cpp` was 8316 lines. It is ~1620, and holds only what a
composition root should: construction, destruction, the dock, and the frame
loop. Everything else is a sibling TU named for what it owns.

| file | owns |
|---|---|
| `MainWindow.cpp` | ctor/dtor, `render()`, the DockSpace and its layout presets, theme + DPI |
| `MainWindow_SlotConfig.cpp` | `plugSlotsFromSettings` — the peripheral composition root, including the runtime seams a DEVICES card may not build for itself |
| `MainWindow_Slots.cpp` | the Slot Config + Internal Disks windows, profile switching |
| `MainWindow_Chrome.cpp` | menu bar, status bar, command palette, `runCommand` |
| `MainWindow_Screen.cpp` | framebuffer upload, `drawScreenImage`, screenshots |
| `MainWindow_Input.cpp` | keyboard, paste, pointer grab, mouse, joystick, file drop |
| `MainWindow_Kiosk.cpp` | the whole kiosk mode: render path, in-game menu, GUI ⇄ full-screen |
| `MainWindow_Media.cpp` | mount/eject/boot policy and the SlotBus queries — no UI |
| `MainWindow_StoragePanels.cpp` | every storage window and file dialog — no policy |
| `MainWindow_*Panels.cpp` | audio, device, settings, misc panel bodies |
| `MainWindow_MemoryMaps.cpp` | the memory-map views |
| `MainWindow_Panels.cpp` | the panel registry binding |
| `MainWindow_Session.cpp` | session persistence — `persistSession()`, settings + window geometry writes, and the IDBFS sync point on the browser build |

The split that matters most is **Media vs StoragePanels**: one decides what
happens to a disk image, the other draws. The panels call in; nothing in
`MainWindow_Media.cpp` calls back out to ImGui.

### The coordinators

The other half of the split went sideways rather than down. Ten
`pom2::*Coordinator` classes hold the *policy* that used to live as `MainWindow`
members, so it is reachable from a headless test and cannot accidentally reach
ImGui. None of them owns a card: `SlotBus` does, and a coordinator that needs
one re-resolves it under `lockState()` at the moment it acts — the rule that
survives a topology rebuild.

* **`SlotConfigurationCoordinator`** (`SlotConfigurationCoordinator.h/.cpp`)
  — the two *non-topology* configuration values: `effectivePlan_` (the settings
  after profile fixtures and the multi-instance policy) and `draft_` (staged UI
  edits, never applied implicitly). Owns `kDefaultCards[]` and `isMultiInstance`.
  SlotBus stays the sole authority for what is actually plugged.
  `SlotConfigurationCoordinator_Build.cpp` owns `buildResolvedPlan`: dispatch
  resolved cards → eligible Premium auxiliary card → runtime overlays → media
  restoration against the finished topology → fresh paced/machine/crystal
  clock fan-out (including slot zero). MainWindow supplies per-card UI and
  transport wiring; the same composition policy runs headlessly in
  `slot_configuration_build`. Media reads keep the stopped-worker rebuild
  exception; the StateAccess argument proves ownership of the machine lock.
* **`SlotRebuildCoordinator`** — the *sequencing* of a topology
  rebuild, as a `Phase` state machine (Stable / Prepared / WorkersStopped /
  Rebuilding) plus eight `Hooks`. Host network workers (FujiNet link, SSC
  telnet) are joined in `stopHostWorkers` with the machine lock released;
  `beginLocked` then detaches consumers and clears the SlotBus. It exists
  to make it impossible to clear the bus before those joins, or to publish
  AI endpoints before the replacement topology is coherent. An exception in
  the middle is recovered by `abandonLocked` (back to Stable, endpoints
  published again), which `MainWindow`'s two rebuild entry points call
  before reporting the failure with the machine paused.
* **`SlotProvisioningCoordinator`** — additive, session-only slot
  provisioning for explicit boot intent (`ensureHdvBootTarget`,
  `ensureSmartPortBootTarget`). It never tears a topology down and never
  rewrites the user's slot plan.
* **`StorageCoordinator`** (the largest by far: `StorageCoordinator.cpp` is
  ~2450 lines, past the 2000-line watch line and held at its ceiling by
  `tools/file_size_budget.txt`, with four `StorageCoordinator_*.cpp`
  siblings — chains, HDV bays, the notch, persistence) — storage topology and lifecycle: cross-card media
  discovery, the three-phase flush/eject policy above, session-only
  auto-provisioning state, and the one definition of the
  `disk_path_slot<N>[_drive2]` settings key (`pom2::diskIIPathSettingKey`).
* **`AudioCoordinator`** — host audio policy: the whole
  `AudioSource` registration inventory (Mockingboard / Phasor / EchoPlus /
  EchoPlusTms5220 / S.A.M. / Porte Parole) plus per-card volume and mute, resolving live cards under the
  machine lock so a profile rebuild cannot leave the audio callback holding a
  dangling card.
* **`PrinterCoordinator`** — host printer-cable policy: it discovers
  every interface card (PrinterCard / Grappler / FujiNet / SuperSerial / CCS 7710), picks
  exactly one by physical priority, drains it, and reports the sources it
  ignored. Its drain also bumps `pom2::mediaWriteEpoch()` — printed output is
  irreversible, so a rewind may not cross it.
* **`NetworkCoordinator`** — the host side of the FujiNet relay: one
  snapshot/apply pair for the panel with the card re-resolved under the lock
  each time, plus the host-only state that has no emulated counterpart (serial
  device scan, helper program paths, status line).
* **`DevicePanelCoordinator`** — the frontend's immutable view of
  slot devices: an `InventorySnapshot` of which slot holds Chat Mauve /
  SmartPort / FujiNet / Uthernet I & II / printer / Grappler / clock / serial,
  captured under `lockState()` so an ImGui panel sees only Snapshot +
  FrameResult and never a raw card pointer.
* **`MouseCoordinator`** — the renderer-free host-mouse boundary:
  which mouse card kind is plugged (None / MAME / AppleWin / IIc, the //c's IOU mouse), the AppleWin
  inspector snapshot and the ProDOS screen-holes snapshot, and the routing of
  host pointer input — without retaining a SlotBus alias.
* **`DebugCoordinator`** — the memory viewer instance and its
  two-phase contract at the emulation-state boundary: read under the lock,
  write after unlocking.

### Coverage, and its floor

`tools/coverage.sh` measures line coverage with clang **source-based**
coverage (regions, not gcov lines: a half-taken `a && b` shows). It exists
because the 2026-08-28 plan named three subsystems as untested —
`TnfsClient`, `FujiNetNetDevice`, `FloppyEmuDevice` — and all three had test
suites. Reading the tree got it wrong three times out of three.

```
tools/coverage.sh              # measure, report, check the floor
tools/coverage.sh --update     # re-record the floor
tools/coverage.sh --html DIR   # browsable per-line report
```

The denominator is **the code the tests link**, not the whole program:
including the ImGui frontend that no headless test can reach would put ~15 000
unreachable lines in it and make the floor a measure of how much UI exists.
The floor is recorded half a point below the measurement, because two runs of
the same tree differ by ~0.1 % and a ratchet that fails on noise is one
somebody switches off.

First measurement 78.90 %. `pom2_core_sdk_consumer` is excluded: it links a
separate project against the installed archive with plain flags, which cannot
work against an instrumented one, and it measures the export contract rather
than POM2's code.

**A skipped test says SKIPPED, not PASSED** *(2026-09-07)*. Coverage measures
what the tests *reach*; this is about the tests admitting when they reach
nothing. ~57 sites did `printf("SKIP …"); return 0;`, so a missing ROM or
fixture produced a green "Passed 0.00 sec" for a binary that verified nothing
— and that is how five registered tests came to be permanent no-ops, their
fixture paths (`disks_5.4/dos33_master.dsk`, `ProDOS_2_4_3.po`) left behind by
the `dsk/` move, including the **only** PROM-driven DOS 3.3 + ProDOS boot
test. Fixing the paths exposed a second defect underneath: `disk_boot_smoke`'s
break condition never fired, so it compared page `$08` after DOS had booted
and run HELLO. The convention is now uniform — **77 means skipped**, every
other non-zero value means failed — and it is applied as a **directory-wide
sweep** over the `TESTS` directory property (the `get_property(... DIRECTORY
PROPERTY TESTS)` block at the end of `tests/CMakeLists.txt`)
rather than test by test, so a new `add_test()` cannot forget it. Related, and
for the same reason: `ci.yml` asserts the suite still declares a floor of tests (**241** then,
**300** today)
(the download-gated Klaus/zexall oracles used to deregister in silence behind
an `if(EXISTS)`), its "no test depends on machine ROM dumps" line was false
(~70 test files open `roms/`) and is gone, `cpu_cycle_count` fails without
relying on `assert()`, `POM2_HAVE_SLIRP` is defined on `pom2_core` and
`pom2_core_test` too (so the tests and the SDK compile the backend that ships
rather than its 315-line stub), and fixed `/tmp` names and ports 36502/36503
gave way to `tests/TestTempPath.h` and a free port picked at run time.

> **Naming note.** ~27 source comments pin a test by its *file* name
> (`prodos_volume_smoke_test`, `vbl_smoke_test`, `storage_coordinator_test`, …).
> `add_test(NAME ...)` drops the `_test` suffix, so those names do **not**
> resolve with `ctest -R`: strip the suffix (`prodos_volume_smoke`,
> `vbl_smoke`, `storage_coordinator`) or run
> `ctest -N | grep <stem>`. Left as-is rather than mass-edited — a comment
> pointing at `tests/<name>_test.cpp` is still pointing at a real file.

**`return 77` belongs above the fixture check, not below it** *(2026-09-07)*.
The sweep above was applied a little too enthusiastically in round 2: three
tests carried it on paths *below* the "does the fixture exist" gate — a ROM
that failed to load, a Liron EPROM that did not parse, a `.2mg` that would not
mount (`liron_boot35`, `smartport_bus_handshake`, `iicplus_boot35`). A real
regression in any of those reported **Skipped**, which is the same lie the
sweep was written to end. Those paths report FAIL again.

**The probes are not tests, and they are now buildable** *(2026-09-07)*. Two
dozen `EXCLUDE_FROM_ALL` tools under `tests/` assert nothing reproducible,
several need media that is not in the tree and a few take minutes — so they
are deliberately outside ctest. But "not a test" had drifted into "not
buildable in practice": nobody knows the target names, and a corpus sweep
concluded *"no built binary can boot an HDV"* while `hdv_boot_dump` sat in the
tree compiling fine. `make probes` (`POM2_PROBE_TARGETS`, near the end of `tests/CMakeLists.txt`)
builds all of them (**24** then, **39** on 2026-11-13), added through `if(TARGET)` so a probe gated on a missing
dependency drops out instead of failing configuration, and registering no
test. Two probe-hygiene fixes with it: `pom2test::probeOutDir()`
(`tests/ProbeOutDir.h`) resolves `--out` → `$POM2_PROBE_OUT` →
`$TMPDIR/pom2_probes` and **never** the cwd, which a run used to litter with
53 untracked PPMs; and `dix_menu_raster_probe`'s extension test is
case-insensitive, so a `DOS13SEC.DSK` no longer takes the SmartPort branch.

**A harness that cannot boot the media it is pointed at reports a hardware
conclusion.** `pom2_headless` never called `loadBootRom13`/`loadLssRom13` — as
`SlotCardFactory` does — so DOS 3.1/3.2 media could not boot there and the
warning blamed `roms/disk2_13.rom` for being missing while it ships
(`pom2_headless.cpp:516,520`). It also forced `PC = $C600`, which an Autostart
ROM does not need and does not want; it now pokes the vector only when the
ROM's own reset vector shows no autostart. `disk_boot_smoke` latches page `$08`
at the PROM's `JMP $0801` handover, stepping one instruction at a time
(`disk_boot_smoke_test.cpp:117-126`) — its previous break condition fired 2.1 M
cycles late, after DOS had booted and run HELLO, and the round-2 replacement
still triggered on the PROM's own `JSR $FF58` slot detect.

The same class caught `madef_phase_probe`, which reported *"MAD EFFECT never
runs"*: it plugged a `MockingboardCard` without `setCpu()`, and a 6522 that
syncs lazily off the CPU's cycle counter early-outs of every sync, so T1 never
expired, no IRQ was raised and the demo sat in its wait loop for ever. The
probe was measuring its own wiring. Its comment now says why the card is
constructed *after* the CPU (`tests/madef_phase_probe.cpp:122-134`).

Two mechanisms keep it this way, and they are different on purpose:

* `tools/check_file_sizes.sh` is the general ratchet — a recorded ceiling per
  file, which may fall and may not rise. `MainWindow.cpp` left it entirely:
  at ~1620 it is below the 2000-line watch threshold, as is every sibling
  (the largest is `MainWindow_StoragePanels.cpp` at ~1870).
* `pom2_enforce_mainwindow_line_limit()` is a **hard cap at configure time**:
  any `src/MainWindow*.cpp` over 2000 lines fails `cmake`. Family-wide on
  purpose — the failure mode was never "MainWindow.cpp grows", it was "the
  file that grows is whichever one is convenient".

**Deliberately a table, not self-registration.** Static registrars in 40
translation units would scatter the UI surface back across the codebase; the
whole value here is that one file answers "what panels does POM2 have, where
do they live, and what persists". Same argument the palette makes for its
non-panel commands, one level up.

### Command palette (`CommandPalette_ImGui`)

Ctrl+Shift+P fuzzy launcher over every menu item, panel toggle, profile,
display mode, layout preset and machine action. Exists because POM2 has 42 menu
items across 8 menus, ~33 toggleable panels, and only four keyboard shortcuts —
reaching "Mockingboard" meant remembering it lives under Devices ▸ Sound.

**Shift is load-bearing in the binding.** Plain Ctrl-P must keep reaching the
guest: CP/M under the SoftCard uses it for printer echo. The chord is also in
`main.cpp`'s `isGlobalKey` set, so the palette opens even when an ImGui text
field has the keyboard — same rationale as F11/F12, the user always needs a way
out.

**The palette knows nothing about what a command does.** The host fills a
`{id, label, category, shortcut, enabled, checked}` list every frame the palette
is open (so `enabled`/`checked` track live machine state) and dispatches the
returned id in `MainWindow::runCommand`. One list, one switch — deliberately not
a callback registry, because the value of the palette is that every command is
visible in one place when you read the source. The ~40 **panel** toggles are the
exception, and for the same reason rather than against it: they come from the
panel registry above, which is itself one readable table — keeping them here
meant a second copy of it, and a third in `runCommand`'s dispatch.

Unavailable commands stay in the list, greyed, rather than being filtered out:
seeing "Phasor (no card plugged)" teaches where the thing lives; silently
omitting it does not.

**Scoring** (`fuzzyScore`, case-insensitive subsequence): +10 per matched char,
+15 at a word boundary, +8×streak for consecutive runs, −1 per skipped char.
Word-boundary and streak bonuses are what make "mock" rank
"Mockingboard (VIA + AY state)" above a label that merely contains m-o-c-k.
Matching runs against `"Category Label"` so "devices mock" works and a bare
category name lists its commands.

**Window height follows the match count**, capped at 10 rows — safe *because
the window is anchored near the top*, so it grows and shrinks downwards and the
query field the user is typing into never moves. A centre-anchored palette would
need a fixed height instead.

### Disk Library: tree, favourites, recents

`DiskLibrary_ImGui`. Was a flat list of ~950 rows carrying full relative paths,
with Size and Date columns in prime position.

The **All media** tab searches the same four cached scans as the individual
5.25-inch, 3.5-inch, HDV and Floppy Emu tabs. Results are grouped by medium,
so each row keeps its original mount/boot/context behavior; an ambiguous WOZ
can appear in both drive groups. The common search box filters each group by
relative path, and an empty search shows the full grouped catalogue.

**Real nested tree.** Two bugs were fixed getting here, both worth remembering:

1. *A flat lexicographic sort does not group directories.* `demo/PLASMAG.dsk`
   (dir `demo`) sorts before `demo/digidream/DD.dsk` (dir `demo/digidream`)
   which sorts before `demo/zzz.dsk` (dir `demo` again). Walking that and
   opening a node on each prefix change emitted `demo` **twice** — two
   `TreeNodeEx` calls with the same ID, which collide in ImGui's storage and
   share one open/closed state. The tree is now built as an actual nested
   structure (`TreeNode` with a `std::map` of children, so siblings come out
   name-ordered for free), folders before files at each level.
2. *ImGui applies tree indentation to the FIRST column only.* The first cut put
   a narrow favourite-star column at index 0, which swallowed the entire indent
   and left every filename flush left regardless of depth — a tree with no
   readable hierarchy. Name is now column 0; the star and the mounted dot are
   inline prefixes.

Tree is used unless a search filter is active; a filtered view shows a flat list
of hits with full paths, which is what someone searching wants.

**Favourites and recents are host-owned.** The panel has no `Settings` access
and no business acquiring one, so `MainWindow` holds both lists (persisted as
`library_favourites` / `library_recents`) and the panel reports a toggle through
`Result` — same contract as the mounted-path list. Recents are driven off the
panel's mount *requests*, not off the cards, so a CLI or drag-and-drop mount
doesn't silently reorder the list behind the user's back.

Both persist into a single `state.cfg` value joined by **0x1F** (ASCII unit
separator): the file is flat `key=value`, and a disk path can legitimately
contain spaces, commas, semicolons and colons, so the separator has to be a byte
a path cannot hold.

**The favourite toggle is in the right-click menu, not a clickable star.** The
row is already a full-span selectable; an overlapping hit target inside it is a
reliable source of mis-clicks, and on a panel whose left-click cold-boots the
machine that matters.

**The notch is in the right-click menu** *(2026-09-08)*. Every image's
context menu — mounted or not — carries "Write-protected", ticked from the
scan's per-file permission (`Entry::readOnly`, one `status()` per file at
rescan), and a lock glyph prefixes a protected row. The host applies a
toggle through `StorageCoordinator::setMediaNotch` and then calls
`noteNotch` so the row flips without re-statting a thousand files. A first
cut that day offered the toggle only on a MOUNTED image, per drive / per
card, and was withdrawn the same afternoon: on the real hardware the
protection is the disk's (see § The notch under Storage).

**A "Mounted" block heads the window** *(2026-09-08)*: one row per loaded medium — a small eject button, a
small lock button, then "S6 D1: name" (Disk II drives per card, the two
3.5" drives, the HDV; an empty drive draws nothing, the tree below is
where a disk goes in). Eject reuses the per-tab requests
(`request525EjectPath`, `request35EjectDrive`, `requestHdvEject`); the
lock is the notch (`toggleNotchPath`), its state fed by the host from the
mounted leaf's `isFileWriteProtected()` — live truth, no stat per frame.

**Every hard-disk volume, and "Mount only" adds** *(2026-09-08)*.
`CurrentlyMounted::hdvs` lists the dedicated block card's image and every
SmartPort bay of HDV kind that holds one (slot, bay, path, notch); the
header draws one row each with an eject that goes to `ejectMediaBay(slot,
bay)`, and the HDV tab marks them all. The library's "Mount only" calls
`StorageCoordinator::mountHdvIntoFreeBay` (its own TU): the dedicated card
while empty, else the first free bay among the card's `unitCount()` — an
empty bay is given the HDV type through `setMediaBayType` first — and a
refusal with nothing mounted when all are taken. "Mount + boot" keeps the
old route (unit 0 / the dedicated card: that is what the slot ROM boots).
Pinned by `hdv_free_bay`.

**No sort selector.** It offered Name / Size / Date, and the latter two forced a
flat list — you cannot group by folder and order by size at once, so they
quietly fought the tree. The header row is worth more as space for search.
Size / Date columns can be hidden entirely (`library_hide_sizedate`), which is
what makes the panel usable in a narrow dock.

**`tools/dedupe_library.py`** removes byte-identical images from `disks_5.4/`,
`disks_3.5/` and `hdv/` — a duplicate on disk is a duplicate in the browser.
Groups by size first and hashes only within same-size buckets, so a
1000-file library costs a handful of full reads. Dry-run by default.

### CRT Settings panel UX

`MainWindow::renderNtscSettingsWindow` (`MainWindow_CrtPanel.cpp`). The panel
is a master ON/OFF toggle, the Monitor II frame tick and the seventeen
glass/demodulation knobs of the monitor on screen:

- **No look-preset row.** A preset row (Clean / Composite TV / Trinitron /
  Arcade) used to be the primary control; it was removed because one click
  overwrote the entire glass block, which made the panel's state hard to
  reason about. Since 2026-11-05 each display mode has its own built-in
  preset and a moved control is stored for that monitor alone; right-click
  puts that one control back. There is no global "Reset to defaults" button
  any more ([§ CRT settings per monitor](#crt-settings-per-monitor-crtpresetsh)).
- The sliders sit under an **`Advanced`** header opened by default
  (`ImGuiTreeNodeFlags_DefaultOpen`) — they are the only controls, so a
  collapsed header would leave the panel empty on open. Grouped
  `Picture` / `Phosphor` / `Glow` / `Glass` / `Analog link`.
- **Default barrel is `0.02`** (`NtscParams::barrel`, `NtscPostProcessor.h`) —
  a hint of tube curvature rather than the visible `0.05` warp it shipped with.
- **Labels lead the sliders.** ImGui's native `SliderFloat` puts its label on
  the *right*, so the panel read "bar → number → name" and clipped the longest
  one ("Phosphor curve (ga…"). Now: `TextUnformatted(label)` +
  `SameLine(labelW)` + `SetNextItemWidth(-FLT_MIN)`. `labelW` is *measured*
  from the widest label so it survives the UI zoom.
- Two decimals, not three — `0.055` on a perceptual knob was false precision.
- While a floating-panel slider is mouse-dragged, its window vertices use
  25% of their normal alpha, except the active label/slider row. This is
  applied after drawing so the background/title bar also fade, without
  changing global style or popup opacity. The next frame rebuilds the draw
  list: release, collapse and close need no persistent fade state. Docked
  panels and slider temporary-text input are excluded.

**The contradictory status messaging is the substantive fix.** A green
"CRT Effects: ON" banner sat directly above a red "Shader unavailable — POM2
falls back to the standard NTSC LUT", which left the user unable to tell whether
any control below did anything. The two statements are about different passes:
only the OpenEmulator *demodulation* shader was missing; the CRT glass stack
(`CrtEffectStack`) is a separate pass that still runs. The warning now says so,
and the master toggle became a low-alpha tinted band with coloured text instead
of a saturated full-width slab.

### Docking + layout presets

POM2 hosts a **DockSpace over the viewport work area** so its catalogued panels become
tabs in a persistent layout instead of a pile of overlapping windows.
`MainWindow::renderDockSpace()` creates it; `applyDockLayout()` seeds layouts.

**Dependency.** Requires the Dear ImGui **`docking` branch** — `master` has no
`ImGuiConfigFlags_DockingEnable` and no `IMGUI_HAS_DOCK`. The pin lives in
`imgui_pin.env` (repo + branch + commit), sourced by `setup_imgui.sh` and both
CI jobs so the three can't drift. Pinned to a *commit* because `docking` is
force-pushed on every upstream rebase. **Multi-viewport stays off**
(`ConfigDpiScaleViewports` / `ViewportsEnable`): it would move panels into
separate OS windows, meaning per-viewport GL contexts and a different render
loop, for no gain here.

**Chrome reserves its own space.** The main menu bar, the toolbar and the
status bar are all `BeginViewportSideBar` windows, each of which adds to the
viewport's work-area inset. `DockSpaceOverViewport` then covers exactly what's
left, so the chrome is never overlapped and no offset is hardcoded anywhere.
The toolbar was converted from a hand-positioned `SetNextWindowPos(WorkPos)`
window for precisely this reason — at 150 % UI zoom it grew taller than the
saved `Apple II Screen` position and the screen window covered it.
Toolbar and status bar both carry `NoDocking`: they're chrome, and without it a
dragged panel can be dropped into the one-line strip.

**`PassthruCentralNode`** on the dockspace: with nothing docked centrally, the
central node would otherwise paint a grey slab over the whole work area.

**Presets dock by literal window title.** `DockBuilderDockWindow` hashes the
name the same way `Begin` does (`ImHashStr` restarts its CRC at `###`, so
passing the full `"Super Serial###sscPanel"` literal is correct). Consequence:
only panels whose title is a fixed string can be placed. The slot-numbered
panels — Disk II, 3.5", HDV, SmartPort, Printer — build their title at runtime
(`"Disk II (slot 6)"`), so presets can't reach them; they float on first open
and stay wherever the user docks them.

Docking a **hidden** panel still matters: the assignment is written into the
window's settings, so when the user later opens e.g. the Memory viewer it
appears as a tab in the assigned group instead of floating over the screen.
That is most of the value of seeding a layout at all.

**Seeding is gated on a persisted flag** (`ui_dock_seeded` in `state.cfg`), not
on "is the node empty". By the time `renderDockSpace` could check,
`DockSpaceOverViewport` has already created the node, so emptiness cannot tell
"fresh install" from "user undocked everything on purpose" — and rebuilding on
every launch would throw away the user's layout.

`applyDockLayout` calls `DockBuilderSetNodeSize` before the first split: split
ratios are computed against the node's size and are unreliable without it.
`DockBuilderRemoveNode` first, so windows the new preset doesn't mention end up
floating rather than stranded in a stale node.

**The screen window's manual title-bar drag is disabled while docked.**
`Apple II Screen` carries `NoMove` (so click-drag inside the screen reaches the
guest's Mouse Card) plus a hand-rolled title-bar drag. Docked, it has no title
bar of its own and the dock node owns its position — left enabled, the computed
rect lands on the node's tab bar and `SetWindowPos` fights the node every
frame: the screen jitters and the tab won't drag out. Hence the
`if (!ImGui::IsWindowDocked())` guard.

Presets: **Reset** (screen above the machine keyboard on the left;
**Drives / Disk Library / Slot Configuration** tabbed on the right),
**Emulation** (widest screen, one storage column, no debug
tools), **Basic Dev** (`DockLayout::Debug`: the screen left, the Debugger
right, the Watch window under it) and **French Touch Dev**
(`DockLayout::FrenchTouch`: the Apple II Screen — Beam Inspector a tab behind
— over the Paint Editor as a split page monitor; the Debugger — Memory
Heatmap a tab behind — over the Watch window). The
menu entries are actions with no checkmarks — the moment a tab is dragged, the
"active" preset stops describing what's on screen.

**Reset is also the fresh native startup layout.** `PanelId::Drives`,
`DiskLibrary`, `SlotConfig` and `Keyboard` carry `defaultOpen = true` in
`PanelCatalog.h`; ImageWriter and inspectors open on demand as additional
right-column tabs. The right column takes 34% of the work area and the keyboard
37% of the left column's height. The keyboard docks by stable `###appleKeyboard`
identity despite profile-dependent titles. A one-shot focus selects Drives
after seeding, independent of panel render order. Native sessions enable the
Monitor II frame by default; saved choices and layouts are preserved. The browser
opens on the Apple II Screen alone (plus Welcome when no ROM loaded): once per
visitor, keyed `wasm_screen_only_layout`, older saved layouts included, it hides
every panel and seeds the Emulation preset so a storage panel opened later docks
in the right column. Later visits retain panel and docking choices. The reference
capture is `pic/POM2-default-desktop.png`.

Kiosk mode bypasses the dockspace entirely (it returns before
`renderDockSpace`); returning to the windowed interface restores access to it.

### Theme + UI scaling (`Pom2Theme`)

`Pom2Theme.{h,cpp}` owns the whole ImGui look: colour palette, widget
geometry, and the scale chain. It replaced a bare `ImGui::StyleColorsDark()`.

**Opaque backgrounds are a requirement, not a taste.** The stock dark theme
leaves `WindowBg` at alpha 0.94. Over a black boot screen that's invisible;
over a running HGR game every panel turns translucent and the content behind
bleeds through (CRT Settings sliders were legible *on top of* Disk Library
rows). Every background in the palette is alpha 1.0. The deliberate, temporary
exception is the floating CRT panel during a mouse slider drag (UI-014): its
draw-list alpha drops so the underlying picture can be judged, while the
active row retains its normal opacity. The palette itself remains opaque.

**Surface ramp — the ordering carries meaning.** `kBg0` window → `kBg1`
popup → `kBgBar` menu bar → `kBg2/3/4` raised (frames, buttons, tabs, in
hover/active order). Two constraints: popups sit *below* frames on the ramp,
otherwise a slider inside a menu has no visible track (both were `kBg1` at
first and the View ▸ Interface zoom slider rendered as a bare grab on
nothing); and frames match buttons so "interactive surface" is one step.

**Accents are phosphor colours** (amber default, P31 green, cold blue, slate)
— persisted as `ui_accent`. Accent is reserved for *state* (checked,
selected, active, focused title bar); buttons stay neutral, so an accented
control always means something is on.

**Scaling contract.** `applyTheme(accent, uiScale, dpiScale)` rebuilds the
style from a default-constructed `ImGuiStyle` every call. That's deliberate:
`ScaleAllSizes()` is *cumulative* (it multiplies live values and folds the
factor into `_MainScale`), so re-theming a live style compounds the padding.
Rebuilding makes the call idempotent, which is what lets the zoom slider
re-apply on every nudge. Geometry scales by `uiScale × dpiScale`; fonts go
through `style.FontScaleMain` / `FontScaleDpi`, which ImGui 1.92's dynamic
font system applies at draw time — **no atlas rebuild** on a scale change.

**DPI source: use the backend helper.** `ImGui_ImplGlfw_GetContentScaleForWindow(window)`,
*not* `glfwGetWindowContentScale`. They differ exactly where it matters: on
macOS, Wayland, Emscripten and Android the framebuffer is already larger than
the window, ImGui's `DisplayFramebufferScale` path handles HiDPI, and the
helper returns 1.0f — querying GLFW directly reports 2.0 there and scales the
UI twice. The helper also preserves the 0.0 that virtual/accessibility
monitors report (imgui #7902); `MainWindow::setDpiScale` clamps it back to 1.
Call it only *after* `ImGui_ImplGlfw_InitForOpenGL` — the Wayland branch reads
backend data.

**Shared chrome primitives.** `verticalRule()` and `indicatorDot()` live here so
the toolbar and status bar speak one visual language. `verticalRule` replaced
literal `"|"` text characters in the toolbar, which inherited the text colour
and baseline and so read as content rather than structure.

Floating windows retain absolute positions in `imgui.ini`; changing zoom does
not rearrange those windows. Docked windows use the viewport work area after
the menu/toolbar/status-bar insets, as described above. Apply a View → Layout
preset to rebuild docking when a different arrangement is needed.

### Two-finger pinch zoom (`PinchZoom.h`)

*(2026-11-28.)* A pinch on a touchpad or a touch screen zooms the view under
the fingers, about the fingers, exactly as the wheel zooms about the pointer.
GLFW forwards no pinch on any platform, so each host is tapped where its
gesture actually arrives, and all of them feed ONE portable event — a
natural-log scale delta, and the focal point in window coordinates when the
source knows it — into `pom2::pinch::router()` (main thread only: GLFW
callbacks, AppKit monitors, the Win32 window procedure and Emscripten's DOM
callbacks all run there, so nothing is locked).

| Host | Source | File |
|---|---|---|
| macOS trackpad | `NSEventTypeMagnify` via a local `NSEvent` monitor (GLFW's content view drops it); `NSEventTypeSmartMagnify` (two-finger double tap) = back to fit. A two-finger scroll is a different event type and never passes through the monitor | `PinchZoomHost_mac.mm` |
| Windows precision touchpad | `WM_MOUSEWHEEL` with `MK_CONTROL`, read off the message by a window procedure chained in front of GLFW's and ImGui's — whether the driver also injects a Ctrl key press is not relied on — and swallowed | `PinchZoomHost.cpp` |
| Windows touch screen | `WM_GESTURE` / `GID_ZOOM` (GLFW registers no touch window, so the default gestures arrive; `SetGestureConfig` asks for `GC_ZOOM` all the same); ratio of finger distances, centre via `ScreenToClient` | `PinchZoomHost.cpp` |
| Browser, Chrome / Firefox / Edge trackpad | `wheel` with `ctrlKey`, diverted in `main.cpp`'s wheel callback (`domCtrlWheelToLog`: the browser's own `exp(-dy/100)`, one event capped at 25 px) | `main.cpp`, `wasm/pinch_zoom.js` (cancels the page zoom) |
| Browser, Safari | `gesturestart/change/end`, cumulative `scale` | `wasm/pinch_zoom.js` → `pom2_pinch_zoom` |
| Browser, tablet / phone | two `targetTouches` on the canvas; their moves are kept from Emscripten's GLFW so the first finger is not also a mouse drag, and the left button GLFW pressed for that finger is released off every widget as the second lands (`pom2_pinch_touch_begin` → `Router::cancelPress`: `ClearActiveID`, then the pointer moved off and the release queued, which ImGui processes in that order), so lifting the fingers clicks nothing | `wasm/pinch_zoom.js` → `pom2_pinch_zoom` |
| Any host | ImGui's Ctrl + wheel (**Cmd + wheel on macOS**, where ImGui swaps the two), converted after `NewFrame` and cleared from `io.MouseWheel`. ImGui never scrolls with its Ctrl down, so it zooms without scrolling | `PinchZoom_ImGui.cpp` |

**Linux** has no native source: X11 carries no pinch and GLFW does not
expose Wayland's `pointer-gestures`. A touchpad driver that synthesises
Ctrl+wheel for a pinch (some libinput + XWayland setups, several desktop
settings) reaches the shared Ctrl+wheel path; a touch screen does not zoom.

**The policy** (`PinchZoom.h`, GLFW- and ImGui-free, pinned by
`pinch_zoom_policy`): every event of a frame sums into one gesture, the last
focal point wins (the pointer when none was given), and a gesture no view
took is dropped at the next frame. One event and one frame are clamped to
×4; NaN and infinities are refused. One Ctrl+wheel notch is ×1.25, the step
the heatmap's own wheel uses; `LadderAccumulator` turns the continuous
gesture into rungs of a discrete zoom (a rung per ×1.25, remainder carried,
reset on reversal). The sign is the platform's — fingers apart zoom in — and
the setting **`pinch_zoom_inverted`** (View ▸ Interface ▸ Zoom ▸ Reverse the
pinch direction; default off) flips it.

**The target.** `pinchZoomNewFrame()` resolves the window under the focal
point with ImGui's own `FindHoveredWindowEx` (front to back, child windows
included; nothing behind an open modal), and records it with its parents.
A view calls `pinchZoomTake(min, max, g)` once a frame from inside the window
it draws in: it gets the gesture only if that window is on the chain AND its
rect contains the point, and only the first such caller does. A rect alone
would hand the gesture to a panel hidden behind a floating window.

**The views**: the memory heatmap (`zoomAt` about the fingers; not over its
minimap), the HGR/DHGR Paint editor (its 1×-16× ladder) and sprite editor
(cell size) — both through `IHgrPaintHost::takePinch`, a virtual that POM1's
host leaves at its default — the Beam Inspector (leaves Fit, scrolls to
keep the point), the ImageWriter paper (Fit width → 25 %-200 % ladder) and
the 3D voxel view (a dolly). The Apple II Screen, the Card Monitor and the
keyboard panel size themselves to their panel and have no zoom to drive.

**Pinned**: `pinch_zoom_policy` (everything below the platform hooks), and
`heatmap_ui_probe` pushes pinches into the router and checks the heatmap
zooms about them, ignores one aimed at its toolbar, takes a Ctrl+wheel
once (×1.25, not the map's own wheel step on top), and that a pinch begun
over a press does not end as a click (fails without `cancelPress`). **Not
run on their hardware**: the Windows window procedure (compiled with MinGW
`-Wall -Wextra -Werror`) and the browser script (`main.cpp` and the exports
compiled with emcc). A brush dot the first finger's PRESS already painted
stays; only the release is cancelled.

### Settings store and layout files

`Settings::resolveStorePath` uses `userConfigDir()/state.cfg`, falling back
to `$HOME/.pom2_state` and then launch-directory `pom2_state.cfg`. The layout
path in `main.cpp` shares the normal configuration directory, but falls back
to `$HOME/.pom2_imgui.ini` or launch-directory `imgui.ini`. Platform locations
and the legacy layout migration are described in the
[user guide](docs/USER-GUIDE.md#screenshots-and-settings).

The settings store is escaped `key=value`, with comments only at line start,
UTF-8 BOM support, unknown-key retention and a 4 MiB input cap. Values escape
backslash, CR/LF and boundary whitespace; keys additionally escape `=` and
a leading `#`. Loading does not monitor subsequent external edits. Saves
publish through a unique temporary sibling and atomic replacement; unchanged
in-memory content is skipped only after this process has written it once.
Kiosk's read-only flag suppresses saves centrally. The existing
`settings_roundtrip` regression covers file encoding, typed accessors,
configuration resolution and unchanged-save behavior.

### MainWindow Pimpl-light

`MainWindow.h` is forward-decl-only for every plugin/panel/controller
— it includes only the headers of by-value members (`M6502.h`,
`Apple2Display.h`, `Mat4.h`, `MouseGrab.h`, `Pom2Theme.h`,
`PrinterScreenDump.h`, `PanelRegistry.h`, `SlotConnectors.h`,
`PostScriptRender.h`, … — its include block is the list) and `imgui.h`.
Plugins, panels and coordinators are owning members behind
`std::unique_ptr<T>` (plus a `vector<unique_ptr<>>` of disk panels);
ctor/dtor/accessor bodies out-of-line so
unique_ptr destruction sees a complete type. Compile-time: `touch
CassetteDeck_ImGui.h` → 3 TUs rebuild; `touch MainWindow.h` → the ~24 TUs
of the MainWindow family (4 before the split into siblings).

No `*Card` pointer is cached at all any more: the accessors
(`MainWindow::primaryDiskII()`, `primaryHdvCard()`, `hdvDevice()`, …) resolve
from the SlotBus on each call, and any pointer they hand back is non-owning
and raw — `SlotBus` owns the cards, and a topology rebuild must not leave a
stale one behind.

- **MemoryViewer_ImGui** — hex + ASCII over 64 KB. Once per frame, under
  the caller's state lock, it copies what the CPU would fetch
  (`Memory::snapshotCpuView` — the banked view, not the flat
  `Memory::data()` mirror), so the viewer never triggers soft-switch side
  effects. Edits go through `Memory::memWrite` (ROM protection applies),
  via `DebugCoordinator` after the read lock is released.
  Per-byte change-flash via frame-counter delta. Search: hex
  sequences and ASCII (raw + high-bit-set).
- **Disassembler6502** — stateless `(mem*, pc) → mnemonic + length`.
- **main.cpp** — GLFW char/key callbacks gated by ImGui keyboard
  capture so editing widgets don't leak into Apple II.
- **Screenshot (F9)** — `screenshot_NNN.png` in `userDataDir()/screenshots`,
  through the atomic temp + rename path. `ScreenshotExport` encodes native RGB
  pixels outside the machine/demod locks; the numbering scan includes old PPMs.
  The `POM2` [PNG iTXt](https://www.w3.org/TR/2025/REC-png-3-20250624/#11iTXt)
  chunk contains UTF-8 JSON (`schema: 1`): `software`, `machine` (profile key),
  `monitor` (CrtPresets key), `video_standard`, `width`, `height`, `crt_enabled`
  and `crt` (all resolved CrtPresets fields plus `pal_mode` and `text_sharp`).
  `capture_stage: "framebuffer_before_gl_effects"` and
  `gl_effects_applied: false` distinguish these context settings from baked-in
  effects. OE GPU capture schedules CPU demodulation before copying pixels.
  No media paths are recorded. Headless and HTTP PPM capture contracts remain
  unchanged. Pinned by `screenshot_export` (pixels, UTF-8, CRCs, numbering and
  failure paths).

### HGR / DHGR Paint editor (hgrpaint/, shared with POM1)

Tools → *Paint Editor* / *HGR Sprite Editor*. The paint window is titled
"Paint Editor" (it edits HGR, GR, DHGR and DLGR and monitors TEXT) but keeps
`HGR Paint Editor` as its ImGui id (`Paint Editor###HGR Paint Editor`): the
id is what `imgui.ini` and `selectDebugTabs`' `FindWindowByName` look up,
and POM2's ImGui hashes only the part after `###`, so saved layouts still
find it. The editor itself (`src/hgrpaint/`, ~7 k lines:
canvas/tools/undo/clipboard + the ii-pix-style image importer with CAM16-UCS
perceptual dithering) is the **portable module shared verbatim with POM1** —
it only talks to the emulator through the `hgrpaint::IHgrPaintHost` seam.
POM2's side is `Pom2HgrPaintHost`:

- **Page monitor** *(2026-11-28)* — the **Monitor** box on the page row
  turns the editor into a read-only view of a video page while the program
  runs: HGR / GR / DHGR / DLGR and **TEXT** (40 or 80 columns, from the
  machine's 80COL; the machine's own character generator, copied into the
  scratch display by `Memory::adoptCharRom`). It writes nothing — the
  editor's page buttons drive the machine's soft switches so the screen
  follows the canvas, the monitor's never do — and it can follow the page
  **on screen** or the one **behind it** (where a double-buffered program
  draws its next frame), by `hgrpaint::scannedVideoPage`: PAGE2 picks the
  scanned page only with 80STORE off ([B] Sather, *Understanding the Apple
  IIe*, Table 8.7). Hover: address, bank and value of the byte under the
  mouse. Idea from French Touch's AppleWin fork (fenarinarsa's page
  monitor). Code `HgrPaintEditor_Monitor.cpp`, host `liveVideo` /
  `renderTextPage`; the rule pinned by `dhgr_paint_model`.

- **Split monitor, as shipped** *(2026-11-29)*: two pages side by side, each with its choice above it, and nothing else — the crosshair, the cell outline, the status lines and the rail described below were built and removed the same day at the owner's request (a point of the screen is read in the Beam Inspector); their rules stay in `PageMonitor.h`, tested and unused by the window.
- **Split monitor** *(2026-11-29)* — the **Split** box next to Monitor
  shows two views side by side, **A** and **B**, for a program that changes
  mode or page during the frame (what the Beam Inspector's band shows above
  it in the French Touch Dev layout). Each view has ONE combo above it with
  the single view's choices: the page on screen, the page behind it, or a
  page picked from the list (the page row loses its buttons while Split is
  on; off, the single view is unchanged). The first time Split is ticked, B
  takes the page behind when A follows the screen, else A's mode on the
  other page. Both pages are drawn at the same scale, so their rows line
  up. **Crosshair**: the point hovered in one view is marked at the same
  beam position in both — a faint cross and the cell it falls in, in each
  view's own grid (280x192 HGR, 40x48 GR, 560x192 DHGR, 80x48 DLGR,
  40/80x24 TEXT) — and one status line per view under the pair gives x / y
  in that grid, the byte's address, main or aux for the double modes and
  80 columns, and its value. **Rail — built and removed the same day** (owner: the Beam Inspector already carries that band; `railAt` and `displayedLines` stay, tested and unused by the window). As built: a strip along each view's left edge,
  green on the lines where the beam displayed that view's mode AND page in
  the last complete frame, white where the line changed mode or page inside
  it and part of it came from that view, dark elsewhere. Its data is
  `IHgrPaintHost::displayedLines` (optional; default: no data, no rail):
  per line the mode, page, MIXED's text band and 80 columns at its first
  byte, the bits of every mode/page it showed, and whether that changed
  inside it. POM2's host builds it from `Memory::displayFrame` — the same
  record the Beam Inspector's band is drawn from (the frame-start switches
  + every throw of the last published frame; the beam view's composite
  while that is on) — copied under one `lockState()` and folded with it
  released: each line at its first byte and at every byte a switch is
  thrown on (`splitColumns`), through `scannedVideoPage`, so a throw that
  changes neither mode nor page (ALTCHAR, MIXED above line 160) splits
  nothing. The rules are pure, in `hgrpaint/PageMonitor.h`
  (`monitorCellAt`, `noteDisplayed`, `railAt`), and pinned by
  `dhgr_paint_model`, which also checks `monitorCellAt` against the single
  view's hover at every pixel. Split and B's choice are not persisted, like
  the rest of the monitor; `setMonitor()` (the layout's call) never ticks
  Split.

- **Window layout** *(2026-11-28)* — page row + toolbar (file, undo / redo
  / clear, zoom, a **View** menu with grid, seams, 4:3, NTSC colour and its
  pipeline, flipbook, ghost, onion skin), side panel (tools, the current
  tool's options, navigator), canvas, then the palette and the status line.
  Every row wraps to the window (`PaintLayout.h`: `layout::Flow`, groups
  kept together; `elideMiddle` for paths and messages, whole in a tooltip),
  every size is in font units (so a UI zoom scales it), the side panel's
  width is computed from the font, and the bottom strip's height is measured
  each frame. Code `HgrPaintEditor_Layout.cpp` (the window),
  `HgrPaintEditor_Dialogs.cpp` (file browser, import preview — sized in font
  units, never larger than the screen, the import buttons outside its
  scrolling body), `HgrPaintEditorTables.h` (zoom ladder, colours,
  patterns, tool icons). **Probe** `paint_ui_probe` (`make probes`): the
  editor with POM2's real host at 1500x900 / 1180x760 / 960x640 / 800x560,
  UI zoom 1.0 and 1.5, in every layout state (tools, DHGR + flipbook +
  ghost + onion, GR, the View menu, the monitor, the split monitor with and
  without the mouse over view A — `g3_monitor_split`,
  `g4_monitor_split_hover` — both dialogs); PNGs under
  `probeOutDir()/paint_ui`, and it fails when one of the editor's windows
  clips its content, needs a horizontal bar (the canvas excepted) or hangs
  off the screen. It sets the editor's state through
  `HgrPaintEditorTestAccess` (a friend, as `HgrSpriteEditorTestAccess`).

- **Pokes** — `PaintCardBatcher` coalesces bulk edits (fill/paste/undo/import)
  into one `stateMutex` hold; bytes land via `Memory::writeRamUnchecked`
  (main) / the raw aux bank (DHGR), deliberately bypassing 80STORE/RAMWRT so
  the editor always edits the plane it says it does. Freehand strokes stay
  unbatched so they appear live on screen.
  **Strokes nest, and the counter is why** *(2026-09-07)*: `beginStroke` /
  `commitStroke` used to bracket on a plain `bool`, so a `Ctrl+X`/`Ctrl+C`
  (or the Copy/Cut buttons) during a batched shape drag opened a second
  stroke, the outer `commitStroke` skipped `endBatch()`, and
  `PaintCardBatcher` stayed stuck at depth 1 — every later poke queued into a
  batch nobody committed, so the canvas kept updating while the Apple screen
  froze for the rest of the session and `batch_` grew without bound. Strokes
  now nest exactly, and Copy/Cut flush an open drag the way `Ctrl+V` already
  did.
- **Canvas render** — a private, never-clocked IIe `Memory` + `Apple2Display`
  pair (`renderScratch`): page bytes staged at $2000/$0400 + soft switches
  per regime (HGR / GR / DHGR), rendered with ColorNTSC (colour) or MonoWhite
  (mono preview, decay 0 → no ghosting). Because the scratch's cycle counter
  never advances, its video-event log never publishes → always the fast
  `renderInternal` path, and the canvas is pixel-identical to the live screen.
- **setDisplayMode** — real $C050-$C05F (+$C00C/D, $C05E/F) writes on the
  live machine so the screen follows the page selector.
- **Files** — raw page dumps and PNGs go through the host's checked
  `saveBytes()`, which POM2 backs with `writeFileAtomic`; `publishBytes` and
  `savePng` take `prepareTempPath` too. The sprite editor's raw/ASM saves used
  to `fopen("wb")` in place and discard `fclose`'s return, so a full disk got
  "Saved sprite" over a file that had just been truncated to nothing. PNG
  encoding is `stb_image_write` (impl compiled in `Pom2HgrPaintHost.cpp` —
  MainWindow's stb_image impl is `STB_IMAGE_STATIC`, so the host TU owns the
  only exported stb symbols, which `HgrImageDecode.cpp` links against).

> **The `hgrpaint/` and `hgrsprite/` changes must be mirrored into POM1's
> copies.** The module is shared *verbatim*, and a fix that lands only here
> makes the two diverge silently.

**DHGR extension (POM2-only additions to the portable module).** Six pages:
HGR/HGR2/GR/GR2 + DHGR/DHGR2 (shown iff `host->supportsDhgr()` = IIe-class).
The model (`HgrPaintModel`) treats DHGR as the **aligned block model**:
140×192 16-colour pixels, each 4 dots of the 560-dot line; dot d lives in
byte-column d/7 (even = AUX plane, odd = MAIN) at bit d%7. A page is one
16 KB pair buffer `[aux 8 KB][main 8 KB]` (= A2FC file order, `.a2fc` load/
save via `loadDhgrImage`/`saveDhgrImage`). The nibble↔colour mapping is
`colour = rotl4(nibble, 1)` — derived from MAME's square-filter decode
(every dot of an aligned group reduces to that rotation) and **pinned by
`dhgr_paint_model`** against the real `renderDhgr` in ColorComp4Bit AND
ColorNTSC plus a lo-res palette cross-pin. Undo entries carry a 17-bit
address (bit 16 = aux plane); selection/text/palette-shift are 280-HGR-only
and disabled on every 16-colour page.

**One gate for "is this an HGR page", `sixteenMode()`.** `switchPage` sizes
the shadow per mode: DHGR takes the 16 KB pair, **DLGR the 2 KB pair**, and
everything else (HGR *and* GR) keeps the legacy 8 KB scratch. The HGR byte
interleave (`hgrByteOffset`) runs to `$1FF7`, so DLGR is the one page whose
buffer that overruns — GR is excluded from the interleave sites for meaning,
DLGR for memory safety. Anything indexing the shadow through the interleave
must therefore gate on `!sixteenMode()`, the single member enumerating the
16-colour pages. Three sites (palette-shift paint, the palette-seam overlay,
the `POM1HGR` save tag) spelled the test out as `grMode || dhgrMode`, which
the later-added DLGR page satisfied: out-of-bounds reads and writes on its
2 KB shadow, plus `emitShadowEdit` / the save tag poking the live machine
across text page 2, user RAM and HGR page 1 (fixed 2026-08-14). Unpinned —
those three are private members reachable only through `render()`, and
`hgrpaint/` has no headless harness; see `docs/backlog/architecture-tooling.md`
§ ARCH-008.

**DHGR image import — two models** (combo in the import preview):

- **560 dots (lookahead, default)** — `imageToDhgrPage560`: ii-pix's
  "4-pixel colour" model (ii-pix dropped 140px conversion in v1.1 as
  fundamentally wrong for DHGR). Every dot is chosen by per-byte-column
  analysis-by-synthesis: 128 candidate patterns per 7-dot column, searched
  by a branch-and-bound DFS (`DhgrColSearcher`, warm-started from the
  previous row) with the in-candidate linear-RGB error walk scored in
  CAM16-UCS via the local Jacobian, then 1-2 cross-column ICM refinement
  passes with ±2-column dirty tracking — the exact architecture of the HGR
  converter, simplified (no palette bit, no bit-doubling, no half-dot
  carry; the right context is candidate-independent). Candidates render
  through the module's own copy of **POM2's exact ColorNTSC DHGR decode**
  (`kDhgrNtscLut` = `Apple2VideoDecode.h` LUT row 0 + `rotl4b(absX+1)`),
  so the optimisation target is bit-identical to what the canvas shows —
  pinned by `dhgr_convert` (decode parity vs `renderDhgr` on random
  planes, exact solid fields with dither off, tone conservation dithered,
  monotone refinement). ~180 ms per photo conversion (vs ~4 ms for the
  block model) — fine for the live-slider preview. The resampler runs with
  `pixelAspect = 0.5` so fit/letterbox stays correct at 560 dots.
- **140 px blocks (Dazzle Draw)** — `imageToDhgrPage`: the aligned block
  quantiser (GR at DHGR resolution). Instant, produces clean 4-dot blocks
  that are easy to retouch with the editor tools, but half the resolution
  and fringing at colour seams.

**LUT provenance (2026-07-12).** POM1's GraphicsCard NTSC LUT turned out to
be MAME's **medium-color row 1** while POM2's ColorNTSC decodes **row 0** —
the source of a ~22 % importer/canvas divergence. POM2's copy of the HGR
scorer now carries row 0 (pinned byte-identical to `renderHiRes` in
`dhgr_convert`); POM1 parity for that array is deliberately dropped. The
16-colour quantisers' `kPalette` RGB values equal
`Apple2Display::kLoResPalette` — cross-pinned in `dhgr_paint_model`.

**2026-07-12 batch (17 items).** Everything below landed in one wave; the
"why" lives in CHANGELOG:

- **Modes**: DLGR pages (80×48 blocks over aux+main text pages; the aux
  nibble displays rotl4'd, so the model stores rotr4 — pinned vs
  `renderLoResDouble`), painted in a 560-dot logical space. Mode selector is
  now `switchPage(mode 0-3, page2)`, `Session::mode` matches.
- **Import models** (DHGR combo): 560-dot lookahead / 140-px blocks / 560
  mono / **NTSC 8-px chroma** (`imageToDhgrPage560Ntsc` — scores the
  86-colour trailing-8-dot ii-pix palette, `DhgrNtsc8Palette.cpp`
  BSD-2-Clause; causal model → no refinement; composite-target only, the
  preview warns). DLGR import = the GR quantiser at 80×48.
- **Tools**: 16-colour clip (copy/cut/paste in GR/DHGR/DLGR + FlipH/V/Rot90,
  mode-tagged `Clip::sixteen`), MacPaint 8×8 patterns (page-anchored;
  brush + filled shapes + 16-colour floods), X/Y mirror symmetry (only
  `applyPlot` — region ops use `applyPlotRaw`), DHGR text (fat 140-px
  glyphs), palette-shift & HGR-parity logic untouched — but DLGR joins the
  other 16-colour pages behind `sixteenMode()` at the three interleave
  sites (see the gate note above).
- **Canvas**: pipeline selector (host `canvasPipelines()` — NTSC / Medium /
  4-bit / Chat Mauve RGB; ChatMauve HGR's native 560-wide frame80 output is
  pair-averaged to the 280 canvas), 4:3 aspect option (all X maths goes
  through the `xs`/`af` factors; minimap has split X/Y scales), DHGR
  fringing overlay (rendered dots vs block colour), onion-skin tracing
  layer (fit/crop-aware placement + UV), flipbook page 1↔2 at N Hz + ghost
  overlay of the sibling page.
- **Screen holes**: GR/DLGR bulk ops mask $x78-$x7F per 128-byte group
  (peripheral scratch); text-page loads go through hole-skipping pokes.
- **Files**: DLGR = 2 KB aux+main pair; `browseDir()` homes to
  `prodos_folder/`, and `buildVolumeFromFolder` parses `NAME#TTAAAA` tags
  (type + aux/load address, pinned in `prodos_volume_smoke`) — the tagged
  default save names make pictures BLOAD-able by name in the synthesised
  ProDOS volume.
- **Sprite editor** (`src/hgrsprite/`, POM1 port, same host seam):
  scratch-page sprite drawing, grab/stamp vs the live screen, ca65 export.
  Layout: the cell size defaults to **Fit** (the shape and colour canvases
  fill the window; the Zoom slider or a pinch takes over, Fit or a smart
  magnify gives it back); the left bar is as wide as its captions — "×2
  colour" (the whole sprite's one colour, live at ×2 only) and "×1 palette"
  (bit 7 of every byte, Violet/Green vs Blue/Orange, live at ×1 only); the
  toolbar rows, the files row and the placement pane flow
  (`hgrpaint::layout::Flow`) instead of cutting, a slider narrows or puts its
  label above it rather than lose it, a long status is elided in the middle.
  **The body is responsive** (`HgrSpriteLayout.h`, pure, no ImGui): WIDE
  (the Stamp pane beside the canvases) only when the column left beside it
  holds both canvases side by side at a useful cell (16/14 of the font, i.e.
  16 px at scale 1.0) and both titles; else NARROW — the canvases on the
  full width, the Stamp pane under them, the files row under that. Decided
  from widths only (monotonic in the width, so no flicker). The canvases go
  side by side or one above the other, whichever gives the larger Fit cell
  (never side by side when the titles would overlap; short titles "Shape" /
  "Colour" when the long ones do not fit the column). Fit never drops below
  8/14 of the font while the width allows more (less for a canvas already
  12 font sizes long): the column scrolls instead. The column's scroll bar
  width is always kept free, so its appearing cannot change the cell. Docked
  at ~465 px (scale 1.0) the 2×16 default sprite gets 11 px cells, two
  154×176 canvases side by side (they were ~85 px). Pinned in
  `hgr_sprite_undo` with the measures POM2's fonts give at 380-1340 px and
  scales 1.0 / 1.5; drawn by `paint_ui_probe` (`sprite_<W>x750_s10|s15_*`).
  The dev sprite
  library section exists only when the host serves a non-empty library
  (`IHgrPaintHost::devSprites`, POM1's; POM2 serves none, so no header).
  **DHGR target** (POM2): the mono shape stamps/grabs/previews/exports as
  140-px 16-colour pixels on the DHGR pair (transparent background;
  export = `name_aux`/`name_main` byte-pair tables).
- **Mono lo-res**: `renderLoRes`/`renderLoResDouble` render nibbles as
  their repeating 14 MHz bit patterns through the phosphor on the Mono*
  modes (absolute-sample indexing, same rule as `fillCompositeSignal`) —
  pinned in `dhgr_paint_model`. The canvas pipeline combo also offers the
  two composite demods (AppleWin Monitor / OE-CPU), which is how the
  NTSC-8-px import is previewed faithfully.
- **Session**: mode/page/zoom/NTSC/aspect/pipeline/dir persisted
  (`hgr_paint_*` settings keys).

**Bug hunt #11 (2026-09-08).** `hgrpaint::fillRegion` takes the fill
pattern (the HGR fill was the one tool ignoring it); `hgrsprite::floodFillMono`
floods a sprite by raw bits — `colorAt` called the edge columns
Violet/Green and a fill never reached them; `hgrpaint::rotateClipCW` is
block-aware for GR/DLGR clips (stored at canvas-pixel resolution, one
sample per 7×4 block); SymX/SymY are offered for the brush tools only.
Pinned in `hgr_paint_fill_pattern` and `hgr_sprite_blit`.

**Edge columns and clip geometry** *(2026-09-09, bug hunt #17)*.
`fillRegion` floods over equal *rendered* colour, and the NTSC sliding
window has no context at x = 0/1 and x = 279, so in that boundary band only
membership is decided from the HGR dither: an edge column continues the
field iff its lit state matches the column two positions inward (so a
border or a lone dot drawn *on* the edge survives). Pinned by
`hgr_paint_fill_edge`, which drives the model through the real painter.
`Clip::blockMode` is recorded at copy time, required to match in
`clipUsableHere()`, and passed to `rotateClipCW` — GR, DLGR and DHGR are all
`sixteen`, so the current mode cannot stand in for the clip's;
compile-verified only, since the editor is constructed inside an ImGui TU.
Noted, not changed: the importers ignore alpha; there is no `HgrRle` module
in the tree (A2FC's `.RLE` pages are decoded by A2FC itself).

## Logging (`Logger.h`)

One `fprintf` to stderr under a mutex, and **every message is sanitised
first** *(2026-09-09, bug hunt #15)*. What is concatenated in is routinely
not ours — a disk path out of `state.cfg`, a host filename, a `tnfs://`
path — and a POSIX filename is any byte but `/` and NUL, so a raw newline or
escape sequence could forge a log line or rewrite the terminal.
`pom2::sanitizeLogText` passes printable ASCII and every byte
≥ 0x80 (UTF-8 byte-identical), turns C0 controls and DEL into visible
`\n` / `\r` / `\t` / `\xNN`, and caps a line at 8 KiB with a marker;
central because there are ~450 call sites and no POM2 message legitimately
carries a newline. Pinned by `log_escape_sanitize`.

**The console has a level** *(2026-11-29)*. A start used to print some fifty
lines, most of them plumbing (which card ROM was found where, audio buffer
sizes, the resets of start-up). The console now prints Info and above — the
version, the machine, the media, anything wrong — and the plumbing is logged
at Debug: `POM2_LOG=debug` shows it, `warn` / `error` narrow it further
(`Logger::setConsoleLevel`). The same Info line repeated within one second is
printed once: start-up builds the default machine and then the saved
profile, so each mounted disk was announced three times; one second, so an
event that really repeats (a save, a mount) is still reported each time.
Neither applies to a sink (`setSink`: a libretro frontend has its own level
filter and gets every line). `tools/wasm_links_smoke.mjs` reads the console
(`booted disk:`, `--mount`): a line a script waits for stays at Info.

## Host control center (Slot Configuration + Floppy Emu)

Two host-side facilities above the slot bus — neither is a bus
device. Both are data-in / actions-out ImGui panels driven from a
snapshot `MainWindow` builds under `stateMutex` and apply the
returned actions itself (mount/eject/persist/restart).

### The connector inventory (`SlotConnectors.h`, 2026-09-12)

Slot Configuration used to render ONE shape for every machine: seven rows
labelled `Slot 1`..`Slot 7`, plus two pseudo-rows for the AUX connector. That
is only true of a II/II+///e. An Apple //c has **no expansion bus at all**
(`ProfileConfig::noPhysicalSlots`) — its peripherals are soldered or hang off
back-panel connectors — so the panel greyed five rows as built-ins, offered a
rear video adapter under the label "Slot 7", and on a //c PAL left exactly one
live row (slot 3) that was dead in every direction: a control that could never
do anything, named after a connector the machine does not have.

`buildConnectorLayout(cfg)` returns what THIS machine has to plug into, as
data (no ImGui, no machine state, so it is pinned by a headless test). A row
exists only if the connector exists, it is named the way the manual names it,
and its `ConnectorKind` says what the user may do with it: `ExpansionSlot`
(pick any card), `BuiltIn` (soldered — read-only), `ExternalPort` (a connector
on the case), `InternalHeader` (the //c's internal expansion connector),
`AuxSlot` / `AuxMemory` (the //e auxiliary connector and its RamWorks size).

| Machine | Sections |
|---|---|
| II / II+ | Expansion slots (7 free; slot 0, the Language Card, is not modelled as a card) · Ports (game port, cassette jacks) |
| //e | Expansion slots · Auxiliary connector (80-column card read-only + RamWorks size) · Ports (game port, cassette jacks) |
| //c | External ports (serial 1 printer DIN-5, serial 2 modem DIN-5, hand controls DB-9, disk port DB-19 = SmartPort chain + 5.25" drive 2, video expansion DB-15) · Built-in devices (internal 5.25" drive, slot 6) · Internal expansion connector (CPU socket: Mockingboard 4c) |
| //c+ | Same, except: serial ports are mini-DIN-8; the internal drive is the 3.5" (slot 5) and the disk port row is slot 6 (external 5.25" + SmartPort chain); the CPU-socket board is the 4c+ (its $C400 page replaces the ROM 5 memory-expansion driver; the mouse firmware is at $C700) |

**A connector is a LABEL over a slot index, not a new mechanism.** Each row
carries the POM2 slot it drives, so the persistence guard
(`slotKeyIsUserChoice`) and the plug back-end are untouched. On a //c the two
user-choosable connectors map to the two slots the profile leaves free: the
DB-15 video expansion to slot 7 (the canonical Chat Mauve slot) and the
internal header to slot 3.

**The settings key comes from `pom2::slotCardSettingKey(cfg, slot)`** —
`slot_N_card`, except the //c-class internal header, which is
`iic_expansion_card`. Every reader and writer goes through it. Sharing
`slot_3_card` with the //e put a //e's Mockingboard inside every //c
(2026-09-17).

**The Mockingboard 4c sleeps until written.** The real board sits in the
65C02 socket and its CPLD leaves $C400-$C4FF to the //c ROM (the ROM 0 mouse
firmware, which the boot code calls) until a program writes into the page.
MAME's `c400_int_r` / `c400_w` do the same with `m_mockingboard4c`. POM2's
latch is `Memory::iicExpansionAwake_`: set by a write routed to
`peripheralForIicRomPage`, cleared by `clearRam` (power-on / cold boot only —
Ctrl-Reset leaves it awake, as MAME's `reset_w` does), carried in the paging
snapshot section (byte 10). Pinned by
`iic_mockingboard_4c`.

The other face of that latch: once awake, the 4c hides the mouse firmware
until the next power cycle, and with it the //c's only VBL interrupt source —
`$C019` on a //c is the VBLINT *latch* (IIc Tech Note #9), which a poller
never sees set while VBL interrupts are off. A2osX 0.95 trips over exactly
this: its Z80-card probe writes `$C400`, its mouse search then finds no
`$D6` at `$C4FB`, and its polled tick never comes, so it never reaches the
shell (CHANGELOG 2026-10-23, pinned in `a2osx_boot`).

Three rules the panel applies on top of the inventory:

* **Built-in beats kind.** A connector whose slot carries a `BuiltInSlot` is
  read-only whatever its kind — the //c's serial ports are sockets you plug a
  cable into, but the 6551 behind them is not a card you can swap. This is
  also what makes the //c PAL's DB-15 row read-only without a special case:
  the profile solders the adapter on at `builtInSlots[7]`.
* **A port offers only what fits it.** `Connector::accepts` lists the card
  keys a connector can carry (empty = the whole catalog, which is only ever
  true of a real expansion slot). A DB-15 video connector cannot take a Disk II
  controller, so the picker does not offer one.
* **Cards you cannot use are listed, not hidden**, under a "Not available on
  this machine" separator with the reason — either *no expansion bus on this
  machine (its forced INTCXROM masks slot ROM entirely)* or *ROM dump
  missing*. A card that silently vanishes reads as a gap in POM2 rather than
  as a fact about the machine in front of you.

Kept from the old panel: the staged model with Apply/Revert, the per-row
staged marker, the LLE/HLE + scope tags, duplicate detection, the Chat Mauve
model sub-row, and the three slot-3 warnings on a //e. AUX memory used to be the one exception — picking a RamWorks size
cold-booted the machine on the spot, the only immediate control in a window
whose whole contract is that nothing happens until Apply, and sitting directly
above an Apply button that did not even count it. It is staged like every
other row since 2026-09-12: it carries the same accent dot, it counts toward
the pending total, Apply persists it with the same rollback as the slot keys,
and Revert discards it.

Pinned by `slot_connectors`, with the controls that give the test meaning: a
//c must expose **no** `ExpansionSlot` and no row named after a slot, a II+ no
internal header and no AUX connector, and on every machine a slot index must
drive exactly one row — otherwise the panel could stage two different cards
into the same slot.

`pendingChangeCount` lives in the same header for the same reason: it is the
window's one piece of real logic — the number on the staged badge and the gate
on Apply — and ImGui offers no seam to test it through. The invariant it
carries is that **a row the user cannot edit must never make Apply offer a
cold boot**: the panel force-feeds the draft with the profile's built-in cards,
so counting all seven slots would badge "5 staged changes" on a //c, where
nothing is editable, behind a button that wipes RAM. Its two sentinels are not
values — an empty Chat Mauve draft and a negative RamWorks draft both mean
"nothing staged" — and a //c-class profile never stages the Chat Mauve model,
since the DB-15 connector fixes it. Pinned in `slot_connectors`, built-in case
included.

### MountableMediaCard + SlotCardCatalog

`MountableMediaCard.h` is the capability mix-in that lets the GUI
drive *any* card with mountable media bays generically — no
`if (cardKey == "...")` ladder. Orthogonal host-side interface
(NOT a bus concern). API: `bayCount()`, `bayInfo(bay) →
MediaBayInfo`, `mountBay/ejectBay/setBayWriteBack`, plus
`bayTypeOptions/setBayType` for bays whose kind the user may pick.

- `ProDOSBlockCard` implements it as a single fixed bay, which
  `CffaCard` inherits as is; `ProDOSHardDiskCard` overrides
  `bayCount()` with its two drives (`kDrives`).
- `SmartPortCard` implements directly over its bays (`unitCount()` of the
  eight, see § SmartPortCard), advertising per-bay type (`""` empty /
  `"35"` 3.5" / `"hdv"` HDV).

`SlotCardCatalog.h` is the single list of user-assignable card types
(`kCardTypes`, index 0 = empty) + ROM-presence probes
(`mouseRomsPresent()`, `cffaRomPresent()`) that gate conditional
entries (Mouse needs both mouse ROMs, CFFA needs
`cffa20ee02/eec02.bin`).

### Slot Configuration + Internal Disks & Media

**Slot 3 is not a boot slot on a //e** *(2026-09-08, bug hunt #6)*. With
SLOTC3ROM off, `$C300` is the internal 80-column firmware and
`bootFromSlot(3)` fails its Appendix-C signature check, so `findFreeSlot`
skips slot 3 on //e-class profiles (a II+ keeps it) and
`SlotProvisioningCoordinator`'s auto-plug reports "no free slot" instead.
Pinned in `slot_provisioning_coordinator`.

**Two windows, because they run opposite interaction models** —
`MainWindow_Slots.cpp` holds both. *Slot Configuration* (Machine →,
`renderSlotConfigPanel`) is **staged**: edits sit in a draft until
Apply, which restarts the machine. *Internal Disks & Media* (Devices →,
`renderMediaPanel`) is **immediate**: Mount / Insert / Eject act on the
running machine. They were one two-column window from 2026-05-25 (when
it absorbed the standalone "Slot Manager" — `SlotManager_ImGui.*`
removed) until **2026-07-28**. Sharing a window made Apply / Revert,
which sat at the bottom of the left column, read as governing the media
column too: mount a disk on the right, hit Revert on the left, and
expecting the mount to come back was a perfectly reasonable reading.
Banners (2026-07-27) narrated the split model; separate windows remove
it. Each window points at the other in its header text.

- **Slot Configuration — card assignment.** Rows come from the machine's
  connector inventory (`buildConnectorLayout`, `SlotConnectors.h`; § The
  connector inventory), so a //c shows ports, not slots 1-7.
  Each row a `kCardTypes` dropdown, EXCEPT profile built-ins
  (`builtInSlots[s]`) which render as locked, greyed `LabelText` with
  "card — built-in …" badge. Duplicate validation uses
  `SlotConfigurationCoordinator::isMultiInstance`, shared with provisioning;
  Disk II is not the only key that permits multiple instances.
  Apply persists each row's `pom2::slotCardSettingKey(cfg, slot)`
  (`slot_N_card`, or `iic_expansion_card` for the //c header) and calls
  `restartEmulationFromSettings()`. The key writes and their exact undo
  (absent stays absent) are `SlotConfigurationCoordinator::writeDraftKeys`.
- **Apply in a loaded session** *(2026-11-29)*. A session brings its own
  layout (`sessionMachineActive_`); the user's keys still describe the user's
  machine, and the quit-time writer leaves them alone. Apply (and the card
  shortcut menu, which goes through it) used to save the session's WHOLE plan
  into them — plugging one SoftCard replaced six slots the user never touched
  — because the rebuild reads its plan from settings. Now `writeDraftKeys` is
  given the session's plan as a baseline and writes **only the slots whose
  draft differs from it**; the rebuild reads the staged plan through
  `setPlanOverride` (scoped to that one rebuild; the profile's built-ins, the
  //c rules and the single-instance policy still apply in `resolve()`), and
  the machine stays a session machine afterwards, so quitting still writes no
  slot key. A refused rebuild undoes the written keys exactly. Still open:
  the rebuild's media resync (`persistRebuildSettings`) writes the session's
  mounted paths into the drive keys, as it always has. Pinned in
  `slot_configuration_coordinator`.

- **Internal Disks & Media — internal disks + mountable ports.** Live SlotBus walk
  (`bus.peripheral(s)`, no global `*Card` pointers, so correct with
  multi cards of a kind). For each plugged card:
  - `dynamic_cast<MountableMediaCard*>` → render bays inline:
    status dot (grey empty / orange WP / green loaded / red error),
    per-bay type select (SmartPort), path InputText + Mount/Eject,
    write-protection notch and Boot slot. Bay counts come from each card's
    live media contract: SmartPort supports configurable chains, CFFA has
    one block backing and ProDOS HDV has two drives.
  - else `dynamic_cast<DiskIICard*>` → internal 5.25" drives (1-2),
    each with path + Insert/Eject, Boot slot. Drive 1 persists to
    `disk_path_slotN`; drive 2 persists to `disk_path_slotN_drive2` through
    `diskIIPathSettingKey`. Both restore from the ordinary startup settings.

  Media actions use `StorageCoordinator`: file reads/decoding and write-back
  commits run outside `stateMutex`, while adoption/state changes run under it.
  The coordinator persists the matching bay/drive keys; insert and eject do
  not maintain a separate panel-only persistence rule. Restored session media
  have a distinct detached persistence contract and do not replace startup paths.

Settings: `show_slot_config` + `show_media_panel` (both persisted;
both cleared in kiosk). Command palette: `panel.slotconfig`,
`panel.media`. Pinned: `slot_multi_card_smoke`.

### Abstraction Levels panel (LLE / HLE)

`AbstractionLevels_ImGui.{h,cpp}` (Help → Abstraction Levels,
`show_abstraction`, palette `panel.abstraction`), fed by
`MainWindow::renderAbstractionPanel`. It is the live face of
[`docs/lle_vs_hle.md`](docs/lle_vs_hle.md) — read that for the taxonomy; what
follows is only the split.

**Static catalog vs live state.** The subsystem table (id, group, level, what
is modelled, why not lower, files) is static data in its own ImGui-free file,
`AbstractionCatalog.{h,cpp}`, mirroring the doc's master table; the Slot
Configuration picker tags every card from it through
`abstractionEntryForCardKey` (which owns the key → row aliases: the SmartPort
variants, the Mockingboard family, the Echo cards). Two invariants are pinned
by `abstraction_catalog`: every key the picker offers resolves to a row (ten
did not until 2026-11-07, CARDS-001), and each group is one contiguous run —
the window prints a heading whenever the group changes, and four headings used
to print twice. Everything machine-dependent comes in as a `Snapshot` the
caller fills, so the panel needs no emulator headers and takes no lock. Plug
state is read from `slotCards[]` rather than from the dozen `*Card` pointers —
one uniform test that also covers the cards MainWindow keeps no pointer to —
**and** from the live SlotBus: `slotCards[]` is the plan, what the user asked
for, and a ROM-gated card refused for a missing dump (CFFA, Slinky, Videoterm,
Workstation, Grappler 1981, PIC) leaves its slot empty while the plan still
names it. Read from the plan alone it showed Active; the rule is
`pom2::slotPlanKeyLive`, pinned by `abstraction_catalog`.

**The "Now" column is the reason it exists.** Every ROM-driven low level in
POM2 degrades *silently* to a working higher one when its dump is absent, and
`docs/lle_vs_hle.md` § "Keeping a level once you have it" names that as a
structural hole. The column reports **degraded**, not merely missing, from the
card accessors: `DiskIICard::usingBitLss` (the honest test — a mounted WOZ
forces the bit-level path even with no `diskii_p6.rom`, read by POM2's own
sequencer, `DiskIICard::ownSequencerStep`), `ClockCard::romFromDump`, `GrapplerCard::isRomLoaded`,
`SmartPortCard::isLironRomLoaded`.

**Six switchable boundaries**, expressed as a choice of *level* rather than of
catalog key: Mouse Card (L0 MAME ⇄ H1 AppleWin), ProDOS block storage (L2 CFFA
⇄ H1 HDV), printer interface (L2 Grappler+ ⇄ H1 synthetic), colour pipeline
(L1 OpenEmulator ⇄ H1 artifact LUT), and two firmware switches — the CCS
7710's PROMs ⇄ POM2's page (`ccs7710_firmware`) and the DAN ][ EPROM ⇄ POM2's
page (`dan2_firmware`), both through `pom2::applySettingWithRebuild`. The three
card swaps go through
`MainWindow::swapSlotCardVariant`, which swaps the card **in place, in the slot
it already occupies** (moving it would be a second unasked-for change, and slot
numbers are baked into most software) and then rebuilds via
`restartEmulationFromSettings` under the same persist/rollback contract as Slot
Config's Apply. The colour pipeline is a render-path change and is instant. A side whose
dump is missing is greyed: offering a switch that would silently land on the
fallback would repeat the exact mistake the panel exists to expose.

### Apple //e keyboard panel

`KeyboardSkin` chooses the photo and hotspot table from the machine profile.
//c, //c PAL and //c+ use `pic/Keyboard_AppleIIc.png`; other profiles use the
//e photo. The replacement //c photo is 1774×887, but its `displayAspect`
uses 2578:908 to match the //e's displayed height at equal width. Hotspots
are fractions of the source image and share the presented rectangle. The
replacement has horizontal Return, backslash at the end of row 2, and a
different bottom row; the separate Reset and Option controls remain above.

`Keyboard_ImGui.{h,cpp}` + the generated `AppleIIeKeyboardLayout.{h,cpp}`
(Devices → Apple //e Keyboard, `show_keyboard`, palette `panel.keyboard`).
A photo of a real //e keyboard (`pic/Keyboard_AppleIIe.jpeg`, shipped via
`packaging/bundle.manifest`) with one hotspot per cap. Point: the keys a host
keyboard has nowhere to put — Open-Apple, Solid-Apple, the //e's own Reset —
are reachable with the real legends on them.

**The hotspots are measured, not drawn.** `tools/gen_keyboard_layout.py` reads
the photo, takes a **75th-percentile** column profile through the middle of
each key row and cuts at the dark valleys between caps. The percentile matters:
this is a European //e whose caps carry two legends (French over US), and the
glyphs put enough dark pixels mid-cap to split one key into two under a median.
Rects are stored as **fractions of the 2578×908 image**, so they track the
picture at any window size and a re-crop means re-running the script instead of
nudging constants. `Show hitboxes` in the panel is the visual check.

Three details the layout encodes:

- The **L-shaped Return** is two rects sharing one `id` — hover tests per rect,
  highlights per id, so either arm lights both.
- The extra **ISO key** at the left of row 4 (legends `> |` / `< \`) is the US
  backslash; **Reset** gets an absolute rect because it sits in its own recess,
  mounted lower than the row-1 caps.
- The photo draws **both** horizontal arrow caps pointing left. That is an
  error in the picture: the table follows the hardware (← then →) and the
  tooltips name each one.

**Latches, not chords** — a mouse has one pointer, so Ctrl+Reset cannot be
clicked simultaneously. Shift and Control are one-shot (cleared by the next
character); Caps Lock and the two Apple keys stay down until clicked again.
Caps Lock defaults **on**, like the real machine's mechanical latch, and
uppercases only A-Z (it is a letter latch, not a shift — which is why the
number row still needs Shift for its symbols). The Apple keys are *levels*:
`renderKeyboardPanel` pushes them to `$C061`/`$C062` every frame while latched,
and releases them when the window closes, so a latched Open-Apple cannot
outlive the window that shows it as down.

**Two sources on one wire — `AppleKeyLatch.h`.** `$C061`/`$C062` bit 7 is
pressed by both the host's Left/Right Alt (`onKey`) and this panel's latches,
so the two halves are stored apart and OR'd in `pushAppleKeys()`; no writer can
express "…and release the other one". They used to assign the shared latch
directly, and because the panel republishes every frame — and because
`keyboardPanel` is never destroyed once built, so its *closed* branch went on
clearing both wires for the rest of the session — **opening the keyboard window
once and closing it disabled Left/Right Alt permanently**: Open-Apple+Ctrl+Reset
stopped cold-booting and every title reading bit 7 as button 0/1 stopped seeing
the keys. It read as an emulator fault rather than a UI one because
`Memory::memRead` ORs the paddle buttons into the same case, so a real joystick
kept working throughout. The close-time release is now edge-triggered on
`kbPanelWasOpen_` as well. Header-only and emulator-free, pinned by
`apple_key_latch`.

**Reset refuses to fire without Control**, exactly as the hardware does — RESET
is wired through the encoder's Ctrl line so a stray knock cannot reboot the
machine. Ctrl+Reset → `softReset()`, Open-Apple+Ctrl+Reset → `hardReset()`,
the same two verbs as F11 / F12. The Del cap sends **$7F**, which is what the
//e's DELETE key generates — not the $08 the host Backspace injects (that is
the left arrow's code, which is what a II/II+ had instead of a DELETE key). The
host keyboard reaches $7F through its forward-Delete key on a //e-class
profile (2026-10-23); Backspace stays the left arrow. Only keys the Apple
keyboard has raise any-key-down ($C010 bit 7): Insert, Home, End and Page
Up/Down do not, the ISO `<>` key does. Open/Solid-Apple + key is typed from
`onKey` (`KeyChord.h` `appleChordChar`), because GLFW sends no character for
an Alt chord.

### ROM Status panel

`RomStatus_ImGui.{h,cpp}` + `RomCatalog.h` + `RomFetch.{h,cpp}` +
`RomImport.{h,cpp}` (Help → ROM Status, `show_rom_status`, palette `panel.romstatus`).
Host-side only: stats files, hashes bytes, takes no lock, and rescans
on demand (open / Rescan) rather than per frame.

**Download missing ROMs.** The button fetches the Apple II dumps POM2
actually probes. **Primary source** *(2026-10-29)*: POM2's own archive,
`kPom2RomArchiveUrl` = <https://archive.org/download/pom2_firm_202611/pom2_firm.zip>
(item `pom2_firm_202611` since 2026-11-19, with the corrected ][+ dump —
RELEASE-012; `pom2_firm` from 2026-11-01 — the first item, `pom2_roms_202610`, and
the test-media item `pom2_testmedia_20261029` both went dark on 2026-10-31;
both were rebuilt from the tree, `tools/fetch_test_media.py` now reads
`pom2_media_20261119_1827` since 2026-11-19, after `pom2_media_20261119`
the same day)
— one zip, downloaded once per run, each dump at `roms/<probed name>`
(`romArchiveMember`). It is not trusted, only checked: every member passes
the same size / CRC32 / SHA-256 gate as any download. **Fallback**, per
entry, when the archive is unreachable or a member is absent or wrong:
[Abdess/retrobios](https://github.com/Abdess/retrobios/tree/main/bios) at
the pinned commit (`bios/Apple/Apple II` plus the MAME card zips under
`bios/Arcade/MAME` and `bios/Arcade/Arcade`). **The pin moved on
2026-11-06**, from `f71b0061` — the last commit before RetroBIOS dropped 26
of the dumps, and from 2026-10-20 the only place 22 of them existed — to
`441d4129`, the merge of RetroBIOS PR #86, which restored them once POM2
1.1.0 shipped no firmware. That is a commit of RetroBIOS's `main` line, and
`main` serves the whole catalogue again (48 distinct paths, all answered at
the pin and on `main` the same day). Two card romsets had moved meanwhile
(`a2mouse.zip`, `a2ssc.zip`: `bios/Arcade/MAME` → `bios/Arcade/Arcade`) and
their URLs followed. When the archive is down (2026-10-31: the item is dark,
403 + an HTML page, which curl 8 reports as exit 56) the run says so in its
summary — "POM2's ROM archive on archive.org is unavailable (…); RetroBIOS
was used instead" — and a page served as the zip is deleted with the run's
scratch dir, never reused (pinned by `rom_fetch_archive_down`, whose
`RomFetchSources::download` plays the servers). `fetchMissingRoms(...,
RomFetchSources)` can restrict a run to one source; `rom_fetch_live_probe` downloads the whole catalogue
from each ALONE (2026-10-29: 49/49 from each; 2026-11-06, at the new pin: 57/57 from each). Entries whose `url` IS the archive are **archive-only** (`romArchiveOnly`: the archive's member serves them and no fallback is asked). **None since 2026-11-06**: the CCS 7710 PROMs and the DAN ][ EPROM were, until RetroBIOS PR #86 brought the first inside MAME's `ccs7710` romset and the second loose — they are ordinary entries now, archive first, RetroBIOS when it cannot supply them; the predicate stays for the next dump only POM2's archive holds. Entries with a null `url` would be **import-only** (`romDownloadable` false — none since 2026-11-01: the
CCS 7710 PROMs, the DAN ][ EPROM): identified by RomImport, listed in ROM
Status, never planned by `romsToFetch()`. The mapping lives in `romFetchCatalog()` — every
`destRel` is a path `SystemProfile` / `RomCatalog` / `CharRomCatalog`
already looks for (pinned by `rom_fetch`). Existing files are skipped
(`findResource`); new ones land in `writableRomsDir()`: POM2's own `roms/`
— the first one in the search roots outside the per-user data dir (beside
the binary,
`./roms` in a checkout) — when `romsDirTakesDownloads` accepts it: writable
and **not inside a macOS `.app`** (a file added under `Contents/` breaks a
notarized bundle's seal, and updating a Mac app replaces the bundle, ROMs
included). Otherwise (AppImage, `/usr/share`, any `.app`): the per-user
`roms/`, the FIRST search root, so the download is still what the machine
loads — on macOS `~/Library/Application Support/POM2/roms`. It creates nothing; the fetch
does. Messages print the folder with `displayPath` (`~` for the home). After each save the fetch checks that `findResource` now
resolves to the file it wrote, and reports a shadowing file in an earlier
root instead of counting a success.
HTTPS is the system `curl`. MAME zips are unpacked in-process
(`ZipMember.h`: stored and deflated members, stb_image's inflater, CRC and
size checked). No host `unzip` / `tar` since 2026-11-18: a member that
reader cannot handle (another method, encrypted) is an error — every archive
POM2 is served is stored or deflate, and the fallback let the downloaded
archive choose to run a host tool whose output was not size-capped.
Disabled under Emscripten (no helper processes).

**2026-09-16 — the collection caught up.** RetroBIOS
[PR #75](https://github.com/Abdess/retrobios/pull/75) (merged 2026-09-14)
added the dumps the button used to have no source for, so the catalogue
went from 18 entries to **38**: //c 16 K / //c 32 K / //c+ / UniDisk
342-0033-A firmware, the Liron, Workstation Card, ThunderClock+, CFFA
65C02 and TransWarp EPROMs (the TransWarp one is not in POM2's own
`roms/`, so it is the single row a complete source tree still fetches),
the Videx LOWER CASE CHIP, the //e FR keyboard-decode and 342-0274-A
8 KB video ROMs, and the six European character generators. Two names
were added for dumps already downloadable under another one, because
they are what the code actually probes: `apple2e_char_us.rom` (the
char-ROM picker's "US Enhanced" row) and `apple2e_char_2k.rom` (the //e
**Unenhanced** profile's first char probe). PR #75 also published loose
copies of the dumps this file used to unzip, so only **two** entries
still come from a zip — pinned by name in `rom_fetch`.

**A present file that is not the expected dump is replaced, never
destroyed** *(2026-09-16, bug hunt)*. The planner re-verifies present files
(`localDumpAcceptable`) and queues the ones that fail — right for a damaged
dump, wrong for a legitimate variant it has no digest for, and it cannot tell
them apart. `installFetchedRom` therefore copies the old file to
`userDataDir()/roms-replaced/` (outside `roms/`, which the packaging ships as
is) before the atomic replace, refuses the replacement if that copy fails,
and leaves an already-identical file alone. `altPresentSize` skips the
digests: they describe the fetched dump, not the alternate. Each run works in
its own `.retrobios-fetch-<pid>-<n>` directory — a shared fixed one let a
second POM2 delete the first one's downloads — and day-old leftovers are
swept. Pinned in `rom_fetch` (no network: the install path is exercised
directly, under a sandboxed HOME).

**Two entries were downloading the wrong file** and had been since the
SHA-256 gate landed, which is what made them visible: `apple2.rom` was
pointed at RetroBIOS's `apple2.rom` (same 12 KB length, different
firmware) when POM2's generic fallback is `apple2-asoft-auto.rom`, and
`apple2e_unenh.rom` at `AppleIIe.rom`, a different 16 KB //e dump —
POM2's image is MAME's two chips concatenated, 342-0135-B ($C000-$DFFF)
then 342-0134-A ($E000-$FFFF), which is what `zipConcat` now assembles
out of `apple2e.zip`. Both entries failed the digest check on every run
and reported "this is not the dump POM2 asked for"; both now install.

**Two sources, neither duplicated.** Machine firmware and character
generators are read from `profileConfig()` (`romProbeOrder` /
`charRomProbeOrder`) for every entry of `allProfiles()`, so a new
profile shows up with no edit here. The peripheral side is
`RomCatalog.h`, which mirrors each card's probe list at its plug site
(`SlotCardFactory.cpp` / `ClockCard.cpp`) and adds the two things the code
can't express: the required size and *what POM2 does when the dump is
absent* — most card ROMs degrade (synthetic stub, embedded default)
rather than fail, and that is the column users actually need.

Verdicts are deliberately unequal:

- **Missing** — error for machine firmware (the profile can't start),
  warning elsewhere.
- **Size** — the only hard check. 256 B PROM, 4 KB EPROM: a mismatch is
  a wrong file, not a variant.
- **CRC32** — always shown for identification, *judged* only where
  `RomCatalogEntry::knownCrc` names a dump POM2 can vouch for (the two
  CFFA 2.0 images from dreher.net). Asserting an unverified checksum
  would turn legitimate variants into false alarms.
- **`(fallback)`** — the probe resolved, but not to its first choice.
  This is the //e Unenhanced profile silently running Enhanced firmware
  when `apple2e_unenh.rom` is absent — previously only a log line.

CRC-32 (IEEE, reflected) is implemented locally: POM2 links no zlib,
and when this landed the WOZ path only wrote the "not computed" sentinel,
so there was nothing to borrow. (A WOZ save writes a real CRC since
2026-11-05, with its own `DiskImage::wozCrc32`.)

**Import by content** *(2026-10-29)* — `RomImport.{h,cpp}`. A dump the user
already has rarely carries the name POM2 probes (MAME's `341-0270-c.4b`,
a forum's `AppleMouse.rom`, a romset `.zip`), and a ROM dropped on the
window used to be refused as "not a disk image". `identifyRom` matches
bytes against every `romFetchCatalog()` SHA-256 — **all** matches, since
the catalogue names some dumps twice (`apple2e_char.rom` =
`apple2e_char_us.rom`). `importRoms` hashes loose files (≤ 256 KB) and
every member of a zip (`listZipMembers` + `readZipMember`, zip-bomb gate
first), plus the multi-chip images the catalogue assembles (`zipConcat`:
the unenhanced //e's two 8 KB chips). Each match goes through
`installFetchedRom` — the download's own gate, the old file kept in
`roms-replaced/` — into `writableRomsDir()`; bytes the machine already
resolves are reported "already present" and not rewritten; an unidentified
file is never installed. Wired to `MainWindow::onFileDrop` (after the
disk-image classifier declines) and to the panel's **Import ROM file...**
button. The machine picks the file up at the next profile switch or
restart. Pinned by `rom_import`.

**`RomFetchEntry::altPresentSize`** *(2026-09-08, bug hunt #10)*: a local
file of that size counts as present even though a download must match
`expectedSize`. On the II+ entry it names the 12 KB six-chip image — a
legitimate II+ firmware that must not be overwritten in a tree that has it
— while RetroBIOS serves the same 20 KB dump POM2 ships, with a SHA-256
(`rom_fetch`).

### Floppy Emu (BMOW)

`FloppyEmuDevice.{h,cpp}` + `FloppyEmu_ImGui.{h,cpp}` — model of the
BMOW **Floppy Emu** (bigmessowires.com): SD-card + OLED + 3-button
gadget that plugs into the disk port and *becomes* a drive. POM2
already emulates every drive type the Emu presents → the class models
the device's *defining* behaviour, not another FDC:

- persistent emulation **MODE** (NVRAM): 4 `FloppyEmuMode`s mapped
  onto POM2's drives: `Disk525` (140 K, Disk II), `Disk35` (800 K
  dumb 3.5"), `Unidisk35` (800 K smart, ejectable), `SmartportHD`
  (≤32 MB ProDOS block). Dual-5.25 and Smartport-Unit-2 (IIgs
  daisy-chain) modes out of scope.
- SD-card **file explorer** — bounded to SD root, `..` + dirs-first,
  case-insensitive, format-filtered per mode (`acceptsFile`: 5.25 →
  dsk/do/po/nib/nb2/woz/2mg; 3.5/Unidisk → dsk/do/po/moof/woz/2mg; Smartport →
  po/hdv/2mg).
- **favorites** — `favdisks.txt` in SD root: optional `automount N`
  first meaningful line (0 never / 1 first / 2 most-recent), then one image
  path per line. Blank/comment lines are skipped. Relative and absolute paths
  must remain inside the SD root after lexical and canonical checks; escapes
  through `..` or symlinks are dropped. The directive is parsed but the UI
  does not consume it for startup mounting.

Actual mounting **routed by MainWindow** into existing controller
devices: 5.25-inch uses drive 0 of the primary Disk II; dumb 3.5-inch uses
the external Sony on a //c+; UniDisk/HD modes route through the storage
coordinator to an intelligent SmartPort/Liron controller. Selecting an image
mounts and boots/resets it. The mode chooses the route, independently of the
extension. The device model only picks the image + mode and is UI/emulator-agnostic
(no ImGui / MainWindow / SlotBus) so format filtering, SD navigation,
and favdisks parsing unit-test in isolation. Ref: BMOW Floppy Emu
Model C manual §3 + §5.

`FloppyEmu_ImGui` draws the device's face: stylised 128×64
blue-on-black OLED + 3 hardware buttons (PREV / NEXT / SELECT), two
OLED views (SD File Explorer + Settings → Disk Emulation Mode).

Virtual "SD card" = `floppyemu/` (separate from Disk Library folders).
Settings: `floppyemu_mode`, `floppyemu_sd_root`, `show_floppy_emu`.
Pinned by CTest `floppy_emu_smoke` (`tests/floppy_emu_smoke_test.cpp`),
including extension filters and lexical/symlink containment for favorites.

## Profile switching internals

**The machine half is `pom2::switchProfile`** *(2026-09-17, TODO G5-6)*.
`ProfileSwitch.h/.cpp` holds the steps with no ImGui and no GLFW — flush,
rewind clear, media snapshot, paging mode and RamWorks, cold RAM, main and
character ROMs, CPU mode, slot rebuild, media restore, pacing, video
standard, snapshot identity, hard reset, persisted key. The window's
`applyProfileTransaction` supplies `ProfileSwitchHooks` (its card composer,
the display's aux memory, the rebuild coordinator, the deferred host
endpoints) and keeps the title, the ROM panel fields and the AI server label.
The hooks run where the inline code did the same thing; the header lists the
order, and `profile_switch` pins it — plus the steps that can lose something
— across //e → //c → //c PAL → //e, a refused flush, and `persist=false`.
`resolveCpuModeSetting` is the `cpu_mode_override` policy, shared with
`MainWindow::resolveCpuMode`.

**Step 6b: the CPU mode is set before the slot rebuild** *(2026-09-08, bug
hunt #7)*. `plugSlotsFromSettings` asks the live CPU whether it is a 65C02
and `SlotCardFactory` picks the CFFA's firmware from the answer (the card
ships `cffa20ee02.bin` for a 6502 and `cffa20eec02.bin` for a 65C02, which
differ in 1979 of 4096 bytes); set after the rebuild, the answer would be
the OUTGOING machine's. `setVideoStandard` (step 10) also computes
`emulatedCpuClockHz()` = the standard's clock × `baseCyclesPerFrame /
cyclesPerFrame` (exactly 1 on every profile since 2026-10-21, when the //c+'s
4× became a `ZipChip` that reaches the fan-out through
`applyAcceleratorClock`; it was 4× there before) and hands THAT
to the speaker, cassette, floppy sounds and every slot card; the Slot
Config re-plug reads the same value, and the toolbar's 1× bucket is the
profile's stock budget. Pinned by `device_clock_fanout` and
`slot_card_factory`. Closed since: an accelerator's multiplier scales the video clock back
(`Memory::setVideoClockRatio(1 / mul)` in `applyAcceleratorClock` — the beam
keeps the crystal's time), so the //c+'s beam no longer sweeps 4× per UI
frame.

`SystemProfile.h/.cpp`. Pinned: `system_profile_smoke`.

**Fresh-install default: `iie-pal`.** With no `system_profile` key in
`state.cfg`, `MainWindow`'s ctor feeds `"iie-pal"` as the *default value* of
that `getString` rather than initialising `activeProfile` to it. That is
deliberate: `activeProfile` is set from the ROM auto-probe (//e if an //e ROM
resolved, else II+), and the branch below it only runs `applyProfile` when the
resolved key **differs** from the probe. Expressing the default as a saved-key
stand-in makes it differ, so `applyProfile` runs — and `applyProfile` is what
actually installs the PAL video standard, the 20280-cycle frame budget and the
`setCpuClock` sweep over every slot card. Setting `activeProfile =
AppleIIePAL` directly would skip all of that and leave a //e running at 60 Hz
while the UI claimed PAL. The default becomes `iic-pal` when no //e ROM was found but the //c firmware
was (`iicOnly` — a fresh package), degrades to the auto-probe when neither
was, and `--ii-plus` still wins over all of them.

The matching **default slot map** is `kDefaultCards[]` in
`SlotConfigurationCoordinator.cpp`, consumed by its `resolve()` and applied
by `MainWindow::plugSlotsFromSettings` (which now lives in
`MainWindow_SlotConfig.cpp`): sl1 `grappler`, sl2 `mockingboard`, sl3
empty, sl4 `mouseaw`, sl5 `smartport35`, sl6 `diskii`, sl7 `chatmauve` — a
default only, overridden by any `slot_N_card` key. **Slot 3 is empty by
design**: on a //e the 80-column card is not a slot card at all (internal
`$C300` firmware + the AUX-connector ext80, both carried by `iieMode`), and a
card there also fights the SLOTC3ROM switch. One consequence of moving slot 4
off `clock`: the legacy `clock_card_enable=false` opt-out in
`SlotConfigurationCoordinator::resolve` is now inert unless the settings file also names `clock` in slot 4.

**32 KB ROM disambiguation**: //e and //c dumps share 32 KB but
encode firmware in OPPOSITE halves. `loadAppleIIRom` takes a
`pickLower16KFor32K` flag set by `applyProfile`:

- //e (`apple2e.rom`): firmware in UPPER 16 KB (file `0x4000-0x7FFF`),
  lower = character ROM. `pickLower=false`.
- //c / //c+ (`apple2c-32Kv0.rom`, `apple2cp.rom`): TWO 16 KB banks.
  Bank 0 in LOWER half (mapped at reset, cold-start at $FA62), bank 1
  in upper (alt firmware: AppleTalk, MouseText, SmartPort).
  `pickLower=true`; upper stashed into `IIcClassProfile::altFirmware_`.

Both halves can carry valid-looking reset vectors → can't auto-detect
from bytes. **Profile is source of truth.** When the generic
`apple2.rom` fallback resolves because no profile-specific dump is
present, the loader emits a warning.

**$C028 ROMBANK** (//c-class): MAME `apple2e.cpp:1907-1923` flips
`m_romswitch` on any `$C02x` access when `m_isiic`. POM2 mirrors via
`isIIcClass`. Alt-firmware read paths additionally require
`IIcClassProfile::hasAltBank_` (32 KB only). `resetSoftSwitches` clears `iicRomBank`
so cold-boot starts in bank 0. On II/II+/IIe, `$C02x` falls through
to cassette. Pinned: `system_profile_smoke::testIicRomBankSwitch`.

**//c-class INTCXROM override**: //c/+ have no physical slots →
internal ROM always at `$C100-$CFFF`. POM2 gates `internalIORom`
dispatch on `(MF_INTCXROM || //c-class)` (MAME `apple2e.cpp:1619-1631
update_slotrom_banks`). `loadAppleIIRom` and `resetSoftSwitches` set
`iieMemMode |= MF_INTCXROM` on //c-class. Pinned:
`testIicInternalRomAlwaysMapped`.

**Built-in slot locks** (`ProfileConfig::builtInSlots`): each profile
carries `std::array<std::optional<BuiltInSlot>, 8>`. //c and //c+ both
lock the same five slots — sl1 + sl2 (the two on-board serial ports as
`ssc`), sl4 (`iicmouse`, the native IOU mouse — firmware at `$C400` on the
//c, `$C700` on the //c+), sl5 (`smartport35`) and sl6 (`diskii`); sl3
and sl7 stay free, except that the //c PAL profile also locks sl7 to
`chatmauve` (`SystemProfile.cpp`). `plugSlotsFromSettings` overrides `slotCards[s]` with forced
cardKey regardless of persisted `slot_N_card`. `renderSlotConfigPanel`
renders locked slots disabled with "built-in" badge. Pinned:
`testBuiltInSlots`.

**//c+ MIG + IWM handshake** (//c+-only): alt firmware (bank 1)
drives a MIG gate-array + IWM. POM2 models the minimum for cold boot:

- **MIG** ([D] MAME `apple2e.cpp:593-699 mig_r/mig_w` @ `mame0287`). Profile hosts
  `migRam[0x800]`, `migPage`, `migIntDrive`, `migHdSel`; routes two
  MIG windows in bank-1 expansion ROM **only when `isIIcPlus &&
  iicRomBank`**:
  - `$CC00-$CCFF` → `migOffset 0x000-0x0FF` (drive enable/disable,
    IWM reset)
  - `$CE00-$CEFF` → `migOffset 0x200-0x2FF` (MIG RAM + auto-incr,
    3.5" head select, MIG page reset)

  3.5"-side decodes → `SmartPortHub::setMig35Sel`/`setMigIntDrive`;
  hub's `recalc_active_device` (verbatim MAME `apple2e.cpp:724-770`).
  MAME `:1917-1922` resets `migPage + m_intdrive + m_35sel` on
  ROMSWITCH → bank 0; POM2 mirrors it **in both copies** of "internal 3.5"
  selected": `IIcClassProfile::migIntDrive_` (what the snapshot serialises)
  and `SmartPortHub::intDrive_` (what routes the IWM; derived state with no
  section of its own). The bank-0 edge clears the profile's copy, and a
  restore pushes `migIntDrive_` then `migHdSel_` into the hub
  (`setMigIntDrive` early-returns on an unchanged value). History:
  CHANGELOG 2026-09-09 (bug hunt #17).
  Pinned by `iic_mig_hub_sync`, which also pins two //c status reads
  MAME's `c000_iic_r` answers and POM2 left on the floating bus:
  RDDHIRES at `$C079/$C07B/$C07D/$C07F` (bit 7 = AN3 latched *inverted*,
  `$ED` where POM2 read `$6D`) and RDVBLMSK at `$C041` (a //c program
  arming its frame IRQ and reading the mask back got a coin flip).
  The mouse-register gap was closed on 2026-09-10 by the native IOU
  model (`iic_mouse_lle`), including its own snapshot section. The last
  residual, `SmartPortHub::sel35_` (MAME's `m_35sel`), has travelled since
  2026-09-17 as an `S35` tail on the MIG section
  (`MemoryProfile_IIcClass.cpp`, `kSel35Magic`), so a restore keeps an
  external 3.5" selected; pinned by `iwm_mig_snapshot`. Cleared: the `$C02x` bank
  toggle on read and write across the whole range, the 16 KB ROM's
  inertness, `$C019`'s latch, the VBL raise at scanline 192 under 262 and
  312, the `$C070-$C07F` ack, IOUDIS, the MIG windows byte for byte, the
  16 KB `$C500` stub arming across reset and snapshot, and the //c+ 4×
  default (the frame budget scales the whole emuCycles-stamped machine,
  so the 3.5" boot is timing-safe: ProDOS at 6.29 M cycles). `migWrite(0x40)` calls
  `iwmDevice->reset()` so alt firmware's per-boot IWM reset clears
  stale state.

- **IWM mode register + WHD handshake** on `DiskIICard` (MAME
  `iwm.cpp:103-114 read / 256-269 mode_w`). DiskIICard tracks
  `iwmMode` + resting `iwmWhd = 0xBF` and intercepts `$C0nE/$C0nC/
  $C0nF` combos in both LSS path and legacy gate. Plain Disk II
  software never drives Q6+Q7 to mode-set state, so existing tests
  unaffected; alt firmware's IWM probe at `$E512-$E522` and
  write-ready loop at `$C8A6-$C8A9 / $C960-$C965` both clear with
  these hooks. Without them //c+ Monitor cold-reset hangs before any
  banner.

**Profile switching = full cold reset** via
`MainWindow::applyProfile(SystemProfile)` → `applyProfileTransaction` →
`pom2::switchProfile` (`ProfileSwitch.h` lists the order; it is the
contract). The steps keep the numbers the window's comments have always
used, so a "step N" in this file, in `CLAUDE.md` or in a code comment means
the same step:

- Read and validate the candidate main ROM through an isolated Memory before stopping
  or changing the live machine. Missing or unreadable firmware refuses the
  switch; failed loads must not preserve an outgoing ROM under a new profile.
  `Memory::AppleIIRomImage` retains the bytes until step 5; installation does
  not reopen a path that may have changed during the outgoing media flush.
- Flush the outgoing media (the worker is already stopped); a refused flush
  ends the switch here with nothing changed.
0. `afterFlush`: stop the host workers (FujiNet links, SSC listeners) and
   commit `activeProfile` — **before** step 7, which reads it to force the
   profile's built-in locked slots.
1. Clear the rewind ring: the ring recorded the previous machine.
2. Snapshot the currently-mounted media so step 8 can re-mount it.
3. `beginLocked`: tear down slot cards under the state lock (the rebuild
   coordinator).
4. Cold-reset memory: wipe RAM/aux/LC + reset soft switches, with
   **`setIIEMode(...)` FIRST** (so `clearRam()` sees the right aux
   configuration, and so `loadAppleIIRom` at step 5 lands in the right map),
   then the RamWorks banks.
5. Load the main ROM (with `pickLower16KFor32K` for the //c / //c+ 32 KB
   two-bank dumps).
6. Char ROM — the toolbar's `charRomLocale` wins over the profile probe.
6b. CPU mode (`resolveCpuModeSetting`: honours `cpu_mode_override`, clamped
   on //c-class) — before the slot rebuild, see above. (It was step 9.)
7. `plugSlots`: re-plug slots from settings (built-in locked slots override
   `slot_N_card`). 7a. `afterPlug`, lock released: deferred host endpoints.
8. Re-mount the media preserved at step 2.
10. Default cycles/frame **+ `setVideoStandard()`** (NTSC 60 Hz / PAL 50 Hz)
    + the snapshot machine identity.
11. `hardReset()`, then restart the worker.
12. Persist `system_profile` (skipped when `settingsReadOnly()`, i.e. kiosk).
13. `publishLocked`; back in the window, refresh the GLFW title, the ROM
    panel fields and the AI server's profile label.

CLI `--preset` triggers the same path (after legacy auto-probe —
wins). Aliases: `apple2`, `apple2plus`, `iie-u` / `iieunenhanced` /
`apple2e-1983`, `apple2e`, `apple2c`, `apple2cplus`, `//e-u`, `//e`,
`//c`, `//c+`, plus the PAL keys `iie-u-pal` / `iieupal` / `iie-unenh-pal` /
`//e-u-pal` / `apple2e-1983-pal` / `frenchtouch`, `iie-pal` / `iiepal` / `apple2e-pal` /
`//e-pal` and `iic-pal` / `iicpal` / `apple2c-pal` / `//c-pal` /
`chatmauve`. `cpu_mode_override` = `auto|nmos|65c02`.

## CLI (CliDispatcher)

**`--load` above `$CFFF` must read back** *(2026-09-08, bug hunt #7)*. The
language card powers up reading ROM and write-protected, so at Phase-C
time a `--load D000:` evaporated while the log said "wrote N bytes", and
the following `--run D000` jumped into Applesoft. `runLoad` reads each byte
back and refuses (short-circuiting the rest, as `runDeferredActions`
intends) with a message naming `$C083`. Pinned in `cli_runner`.

`CliDispatcher` (parser, no `EmulationController` dep) + `CliRunner`
(Phase-C runner — split out so parser is unit-testable). Three
phases: **A** parse, **B** pre-boot (preset / ROM / display / speed),
**C** post-boot deferred actions (`--load addr:file`,
`--snapshot-load`/`--snapshot-save`, `--session-load`/`--session-save`,
tape ops, paste, run, step). Snapshot loads require the matching machine;
session loads reconstruct it. See [the session contract](docs/session-format.md)
for supported devices, detached media and refusal conditions.

The runner submits actions in order and stops the sequence after a reported
failure. Execution is asynchronous: `--step N` queues a step count through
`requestStep`, then continues to the next action without waiting for those
instructions to finish. A following snapshot/session save is therefore not
a guaranteed post-step checkpoint. `--run` resumes the worker; `--paste`
queues input that the guest consumes later. CLI ordering does not make these
operations a synchronous execution script.

Flags: `-p`/`--preset ii|ii+|iie-u|iie|iic|iic+|iie-u-pal|iie-pal|iic-pal`,
`--speed`, `--cpu-max`, `--display`, `--ii-plus`/`--ii+`,
`--ai-control[=PORT]`, `--kiosk`, `--ezcolor[=N]`,
`--tape`, `--save-tape`/`--save-tape-format aci|wav`,
`--35-disk1 path`/`--35-disk2 path`/`--35-disk3 path` (//c+ internal,
external 1, external 2), `--blank-disk [drive:]path`,
`--prodos-folder dir`, `--load addr:file`,
`--run`, `--paste`, `--step`, `--play`/`--rec`/`--rewind`,
`--snapshot-save`/`--snapshot-load`,
`--session-save`/`--session-load`,
`--fujinet[=PORT]`/`--fujinet-serial[=DEV]`/`--fujinet-slot N`,
`--slot N=KEY`, `--printer-port N:k=v,…`,
`--rgb-card-invert-bit7[=on|off]`, `--trace-brk` (BRK state + PC trace to the log, `M6502::setDebugBrkTrace`),
`-h`/`--help`, `-v`/`--version`.
`printUsage()` is the source of truth.

The `--35-disk1/2/3` options call `mountOnboard35` during startup and do not
request a boot. They require the //c+ profile (otherwise they warn and are
ignored), accept supported 400/800 KiB GCR media and do not select a slotted
SmartPort/Liron unit. The source parser and mounting paths define these
restrictions; the flags do not enable SuperDrive MFM mode.

**Positional disk + `--kiosk`**. First non-flag arg → `CliPlan::
bootDiskPath`; `--kiosk` → `CliPlan::kiosk`. `main.cpp`:

- Picks slot by content via `classifyDiskForSlot(path)`, then calls
  `MainWindow::insertAndBootImage(path, err)` (shared with Disk
  Library UI; `routeMount35`/`routeMountHdv` are `MainWindow` methods
  so both callers route identically — SmartPort unit auto-create,
  //c+ on-board hub, HDV card vs SmartPort unit 0). 5.25" →
  `DiskIICard::insertDisk` + `bootFromSlot`.

- **HDV auto-provision**: an HDV needs an HDV/SmartPort card. A saved
  config may have only Disk II cards. `ensureHdvCardForBoot()` asks
  `SlotProvisioningCoordinator::ensureHdvBootTarget`, which first reuses a
  plugged CFFA, HDV, SmartPort or Liron card, and only then plugs a
  `ProDOSHardDiskCard` into a free slot (searched from 7) for the session.
  On a //c-class profile it never plugs one — slot cards are masked by the
  forced INTCXROM there — and refuses unless the built-in slot-5 SmartPort
  exists. Plug **not persisted** — user's GUI config stays untouched.

- **No persistence in kiosk**: the shutdown `settings->save()`
  (`MainWindow_Session.cpp`) is gated `if (!settingsReadOnly())` — true in
  kiosk *and* for the whole life of a session launched with `--kiosk`. `imgui.ini` is also disabled. Bare `POM2
  <disk>` in GUI *does* persist.

- Defers boot to small frame countdown in main loop (UI thread between
  frames, after worker is up + slots plugged) → no race with CPU
  thread.

- `--kiosk` → exclusive full-screen from primary monitor's video mode
  (`glfwGetVideoMode` + `glfwCreateWindow(.., monitor, ..)`, copying the
  mode's bit depths + refresh into the hints so it's a windowed-fullscreen
  with no mode switch); `io.IniFilename = nullptr`; `setKioskMode`.
  No monitor / video mode → warns + falls back to a windowed canvas.
  `render()` short-circuits to `renderKiosk()` — one borderless
  full-viewport window (`drawScreenImage()` letterboxed on black), no menu
  / toolbar / panels / dialogs. **Quit = Alt-F4**, handled explicitly in
  `glfw_key_callback` (`main.cpp`): `key == GLFW_KEY_F4 && PRESS && (mods &
  GLFW_MOD_ALT)` → `glfwSetWindowShouldClose`, so it works even in exclusive
  full-screen where no chrome offers a way out and some WMs don't intercept
  the combo. Feeds the normal clean-shutdown path (pending saves / tape
  dumps still run). No Escape-to-quit.

- **What still runs in kiosk**: `render()` calls
  `pollJoystickAndPushToMemory()` + `updateAutoTurbo()` before the
  `if (kiosk_)` short-circuit, and the short-circuit itself keeps
  `driveRewindHold(F6)`, so joystick/paddles, disk auto-turbo, and F6
  hold-to-rewind behave identically **while the in-game menu is closed** —
  F6 is deliberately inert with the menu open (a `releaseHold` would end in
  `rewindEndAndResume` → `Mode::Running` behind the paused overlay;
  `updateKioskMenu` also re-parks the worker every frame a pause is wanted,
  as a belt-and-braces against anything else resuming it). The
  unconditional global keys (F11/F12 reset, F9 screenshot, Left/Right Alt =
  Open/Solid Apple — `main.cpp` `isGlobalKey`, routed even when ImGui has
  keyboard focus) still reach the guest — except while the menu is open:
  `onKey`/`onChar` early-return on `kioskMenuOpen_`, because the menu's
  keyboard fallbacks are polled via `ImGui::IsKeyPressed` and the overlay
  never captures the keyboard, so every menu navigation key would otherwise
  ALSO land in the $C000 latch (Enter double-typed, Esc delivered a stray
  $1B on resume). Only the chrome (menu/toolbar/panels, and their
  toolbar-only actions) is gone.

- **`POM2_AUTO_QUIT=<N>`** (env, `main.cpp`) requests
  `glfwSetWindowShouldClose` after N seconds — a general headless-run /
  automation self-quit hook.

- **Kiosk in-game menu** (`openKioskStartMenu` / `updateKioskMenu` /
  `renderKioskMenu`, MainWindow; pages `KioskPage::{List,Keys,RomDirs,
  Browse,Quit}`). The pad's **Start** (standard GLFW gamepad mapping via
  `JoystickInput::UiNav`) — or **F1** as a fallback when the pad has no SDL
  mapping (F10/Ctrl+Alt+F are the full-screen toggle, so using either here
  would open the menu in the same frame the user entered kiosk) — opens a
  two-zone Start menu: **GAMES** lists every image
  `classifyDiskForSlot` recognises (5.25"/3.5"/HDV) across the booted
  disk's folder + the persisted extra ROM folders (`kiosk_romdirs.txt`,
  outside the read-only `state.cfg`), sorted by name-proximity so the
  mounted title's other sides float to the top (● marks the mounted disk,
  matched canonically so relative launch paths still hit). **ACTIONS**
  holds Restart (`bootFromSlot`, `coldBoot` with no Disk II) / Keyboard /
  ROM folders / Exit kiosk (back to the windowed GUI, machine running —
  `toggleKioskMode`) / Quit.
  Activating a 5.25" hot-swaps it **in place, no reboot** (`insertDisk`
  under `stateMutex` — flip-disk gesture) and keeps the menu open so a
  Restart can follow; a 3.5"/HDV routes through `insertAndBootImage` and
  boots immediately. **Select** (or **K**) toggles the live keyboard band
  (machine keeps running; grid cells go through `Memory::queueKey`).
  **B/Esc/Start** dismiss. Every Start-menu page parks the worker
  (`kioskSetPaused` → `Mode::Stopped`, speaker flushed on resume); the Keys
  band does not. Menu→game input isolation is two-sided: while open,
  paddles/buttons are fed centred/released and `onKey`/`onChar` are gated;
  on close, `kioskSwallowPad_` keeps the shared face buttons + D-pad
  (Circle/Cross double as menu B/A **and** Apple PB0/PB1) suppressed until
  the pad is fully released, because the poll samples `kioskMenuOpen_` one
  frame behind `updateKioskMenu`. The overlay omits
  `NoBringToFrontOnFocus` and calls `SetNextWindowFocus()` so it sits above
  the opaque full-viewport kiosk window; text is scaled up with
  `SetWindowFontScale` (per element, `MainWindow_Kiosk.cpp`) — re-applied
  inside the list child (a child is a separate ImGui window
  with its own scale).

Pinned: `cli_kiosk_test` — a **parser-only** smoke test (links against just
`DiskImage.cpp`): it asserts `parseCli` captures the positional disk +
`--kiosk` flag and `classifyDiskForSlot` picks the slot; it does not drive
the full-screen window. Since 2026-09-16 it also pins every flag's effect on
the plan (table-driven) and scrapes both CLI sources — this parser and
`pom2_headless.cpp`'s — failing when the usage text and the parser disagree
on the set of flags (`POM2_TEST_SOURCE_DIR`).

**Bug hunt #10 (2026-09-08).** `--ai-control=` and `--fujinet=` parse their
port with `parseIntPositive` like every other numeric flag: `atoi` armed
8080 for `8080junk` and wrapped `4294967376` to a valid 80 (pinned in
`cli_kiosk`). `profileUsesLowerRomHalf()` (SystemProfile.h) is the one
spelling of the //c-vs-//e 32 KB slicing; File > Reload ROM and the Welcome
panel's reload used the //e slicing on a //c and rebooted into bank 1 with
`$C028` dead (`iic_rom_bank_slice`, whose source scan refuses a
`loadAppleIIRom(` call that leaves the half unsaid).

## Clock & threading

`POM2_CPU_CLOCK_HZ = 1 022 727` (14.31818 MHz / 14). 65-cycle "long
cycle" TV alignment NOT modelled. Three modes in
`EmulationController`: **Stopped** (50 ms idle), **Running**
(`cyclesPerFrame` per frame tick — 60 Hz NTSC, 50 Hz PAL, paced by `frameIntervalNs` — frame / clock, 60.05 / 50.08 Hz), **Step** (one instruction).
`M6502::run(maxCycles)` returns *actual* cycles → passed to
`Memory::advanceCycles()` so paddle RC stays synced. Single
`stateMutex` guards CPU + Memory.

CPU → audio/UI events carry an `emuCycles` stamp. Consumers measure
cadence in emulated CPU cycles, not wall-clock frames (disk-turbo
bumps the CPU to ~60×, which collapses wall-clock gaps to zero
across an audio-buffer tick). Canonical example:
`FloppySoundDevice::drainCommands` uses the cycle stamp passed by
`DiskIICard::seekPhaseW`.

**Run-control fixes** *(2026-09-08, bug hunt #11)*. `workerAlive_` tells a
live worker from a dead-but-joinable one, so `start()` after the barrier
caught a throw reaps the corpse and spawns a replacement instead of
clearing `workerParked_` for a thread that never sets it again (the next
`stop()` spun for ever). The worker retires its Step with a
`compare_exchange` so a Run pressed right after a single step is not
overwritten; `setMode(Stopped)` cancels `stepsPending`; every resume in
`bootFromSlot` un-suspends the audio bus like `setMode` does. Pinned by
`controller_mode_races`.

### Debugger (`Debugger.h/.cpp`, `Debugger_ImGui.*`)

**Breakpoints of three kinds, a Watch that only looks, and the beam as a
condition** *(2026-11-27, French Touch's second round)*. Grouik's report:
"the WATCH part is really a BPMR/W — and it does not even show the value".

- **The words.** A *breakpoint* stops the machine: on the PC (**BP**), on a
  read (**BPMR**), on a write (**BPMW**) — AppleWin's names, one list
  (`Debugger_ImGui_Breakpoints.cpp`), each memory row showing the byte there
  now. A *watch* is a value looked at and stops nothing: the **Watch**
  window (`Debugger_ImGui_Watch.cpp`, panel `panel.watch`, list in
  `DebuggerWatchList.h`, persisted as `debugger_watch_list`), byte / 16-bit
  word / binary, highlighted when it changed since the previous stop (while
  running: since the previous UI frame). It reads through
  `Memory::peekCpuView` and arms nothing, so the CPU stays on its fast loop.
  A bank-qualified entry has a value only while that bank is the one mapped.
  The engine keeps its `Watch*` names (`setWatchpoint`, `Reason::WatchRead`):
  only the interface was renamed.
- **Created bare, conditioned afterwards.** The gutter, a right click on a
  line of the listing (break here / when the operand is read / written,
  watch the operand, run to here, set PC) or on a byte of the Memory viewer
  (`DebugAddressMenu.h`) creates one; the "When" cell of its row opens the
  editor. The Memory viewer draws under `stateMutex`, so its menu only
  records the pick and `MainWindow` applies it once the lock is released.
- **Gates** (`Debugger::Gate`, `gateOpens`). Any breakpoint may require the
  **beam** inside a window of V and H (BeamPosition.h's numbering; minimum
  above maximum wraps), a memory breakpoint may test the **byte** read or
  written, and both may let N qualifying **passes** go by; every breakpoint
  counts its passes. A PC breakpoint is judged at the instruction's first
  cycle, a memory one at the cycle of the access (`videoAccessCycle`) — "stop
  on a write to `$C054` outside horizontal blanking" is one row. `Hit` carries
  that cycle and the banner prints it. An NMOS read-modify-write reaches the
  hook twice (the dummy write of the old value, then the result): the gate
  judges the SECOND, takes back the pass and the stop the first one made, so
  `INC $10` is one pass and "written == $05" does not fire on a byte that
  ends `$06`. A 65C02's dummy cycle is a second READ: same rule, one read.
  On a read-and-write breakpoint the read and the write each keep a pass.
  The debugger's own writes (Memory viewer, assembler: `patchMemory`) are
  no access at all. A pass is an arrival however it is made: stepped
  through by hand, or landed on by a transient, it counts. A pass counted for an instruction an interrupt then took the place
  of is taken back (`onInterruptEntered`): it is offered again after the
  RTI.
- **Run to the beam** (`Debugger::setRunToBeam`,
  `EmulationController::debugRunToBeam`). A transient stop at the first
  instruction boundary at or after an absolute beam-clock cycle — up to one
  instruction late, never early. It names a time, not an address, so it
  also fires while a card's processor holds the bus (`beamStopDue`, asked
  between the card's instructions; `Hit::busMaster`). From the Beam Inspector: Next line, Next
  frame, VBL, a right click on the picture, a right click on a row of the
  switch list.
- **Beam Inspector.** The beam marker is a cross over the whole picture in
  two tones (dark edge, a core of the user's colour,
  `screen_inspector_beam_colour`): any single colour is one an Apple II
  picture can be. In blanking, an arrow on the edge the beam is behind. Drawn
  with the beam view on and whenever the machine is stopped. "Switches" lists
  the frame's soft-switch throws: the V and H of each, the byte it takes
  effect from by the PAINTER's rule (`Apple2Display::eventByteColumn` — it
  differs by switch), and **the instruction that threw it**
  (`Memory::VideoEvent::pc`); a click sends the Debugger's listing there.
  The CPU keeps no "address of the instruction in progress" — that is a
  store per instruction on the hottest path — so `Memory::videoEventPc`
  works it back from the program counter during the access: three bytes
  back when the operand's high byte is `$C0` / `$BF` (an absolute form),
  two otherwise (an indirect); when that byte is ambiguous (an indirect
  through a pointer at `$C0` / `$BF`) the opcode's addressing-mode bits
  decide. The beam view's composite carries a
  seam event at the beam that no instruction made (`kComposite`): the list
  leaves it out.

- **Step Back and Run Back** (`EmulationController_TimeTravel.cpp`). A 6502
  does not run backwards and POM2 keeps no undo log; it has the rewind ring,
  the whole machine once per video frame. *Step Back* restores the newest
  frame before now and re-executes to the instruction before this one —
  counted, not timed: run to the present counting instructions, restore
  again, run one fewer. *Run Back* replays the frames newest first, each up
  to where the next begins, and lands on the LAST boundary a breakpoint (PC
  or memory, with its conditions) would have stopped at; with none in the
  history, on its oldest point. The debugger is told it reads the past
  (`Debugger::setReplaying`, `probeInstruction`): no pass is counted,
  "ignore N" does not apply, and none of the hook's methods is called, so a
  trace file, the profile and the OS-call traces see nothing. The frames after the one
  replayed from leave the ring, as with the Rewind panel's "resume here".
  Shift+F7 and Ctrl+F7 (not Backspace: it corrects a value typed in one of
  the panel's fields). The rewind is off by default; a "Rec" box beside the
  two buttons shows and toggles it (the Rewind panel's Record — owner's
  ruling, 2026-11-27: recording is the user's to turn on). A landing first
  re-executes the two frames leading to the one it restores, so the video
  soft-switch log and the published frame are rebuilt
  (`Memory::setKeepVideoLogOnRestore`): without it the Beam Inspector had
  no page flip left to show after a step back.
  Both buttons are greyed, with the reason in their tooltip
  (`debugCanStepBack`), when the machine runs, the rewind is not recording,
  no frame is older than now, or a write a rewind cannot undo has landed.
  The replay keeps the CPU hook ATTACHED (and calls none of its methods):
  `M6502::step` splits an interrupt entry from the handler's first
  instruction only when a hook is present, and a breakpoint on a handler's
  first instruction — the usual place — would otherwise sit inside a step
  no replay could see or land on. While a card's processor holds the bus
  the parked 6502's PC is not probed. Measured on a Mockingboard T1 IRQ
  every 1000 cycles: 3000 forward steps then back, every boundary identical
  (64 KiB as the CPU sees them, registers, cycle), and a run of five frames
  replayed back and forward lands on the same cycle and state.
  **The replay is CHECKED** (`ReplayWitness`, `standsOn`). A rewind frame
  does not hold everything that steers the machine — the host's time read by
  the No-Slot Clock, the phase of the AppleWin mouse card's 60 Hz timer on a
  PAL machine, a 6522's "flag just set" bit, the sub-tick of an accelerated
  bus clock — and no list of barriers can promise to have fenced them all.
  So before anything the present is witnessed (processor, cycle, the 64 KiB
  the CPU sees), and the replay, run from the frame to the present, must
  stand on it exactly; otherwise the verb is given up, the machine put back
  from the frame captured on the way in, and the way back closed until the
  machine has run on. What follows is why a replay is usually exact; the
  check is why a wrong one is never landed on. Run Back checks every
  frame's replay this way: the newest on the present, an older one on the
  next frame's recorded state, taken as that frame is restored.
  **No replay crosses what the machine's own code cannot reproduce**
  (`replayBarriers_`, an ascending list of cycles; `markReplayBarrier`,
  `replayBarrierFor`): a change of an accelerator's
  speed (Zip Chip, TransWarp, FASTChip, the //c+ — the worker samples it
  every 4096 cycles, a replay keeps its frame's ratio, the beam would end up
  elsewhere) and a reset verb (the ring keeps its frames across a soft or
  hard reset; a replay from before one would run the old program past it).
  Back is open down to a barrier, not across it, and the buttons say so. A change
  made by hand while the machine stands still — a byte in the Memory viewer,
  the PC (`noteChangedByHand`) — is a barrier too: a Step Back from a frame
  before it would silently undo it. They are
  also refused while a paste is being typed (the replay would swallow it),
  while a cassette plays (the tape would run ahead), and while a card
  holds a host connection that restoring its state would close
  (`SlotPeripheral::holdsHostConnection`: an open Uthernet II socket,
  frames an Uthernet I received and the guest has not read, bytes a Super
  Serial Card received). The paint editor's writes and the AI
  control server's register and memory writes raise the same barrier as a
  change made by hand.
  **The present is captured as a rewind frame before any replay**
  (`capturePresent`), so a replay given up puts the machine back exactly,
  not by a second replay that would fail the same way. Run Back works for
  0.8 s at most (it holds the state lock on the UI thread, and a RamWorks
  frame is megabytes to restore; `setRunBackBudget` is the tests' seam),
  then lands where it has got to and says so (`Reason::RunBackPaused`): Run
  Back again goes on. A Step Back takes
  one entry off the execution history — the instruction it un-did — and
  keeps the profile; a time jump from anywhere else still clears both.
  While a replay runs the cards' trace lines and a card Z80's BDOS trace
  are muted (`OsCallTrace::setMuted`).
  **Nor a byte exchanged with the outside** (`HostIoEpoch.h`): a serial
  peer, a network or a MIDI port cannot be rewound, so the cards with a
  host side count their exchanges — `SuperSerialCard` (a byte sent, a
  received byte taken), `PassportMidiCard`, the Uthernet I's CS8900A (a
  frame sent or taken), the Uthernet II's W5100 (a socket command) and a
  FujiNet call; not a register poll, which a network driver does every
  frame — and a rewind capture that sees the count
  moved puts the barrier on itself. It is not the
  media-write epoch: an ordinary rewind scrub over a serial session stays
  the user's call. Host INPUT goes through the same counter: `Keyboard` (a
  key latched, a held key changing, a pasted character taken),
  `PaddleInputs` (a value or a button changing; Shift and Control only when
  a wiring carries them) and the three mouse devices report a CHANGE, never
  a state being restored. Three rules make that usable (the comment on
  `hostIoSeen_` in `EmulationController.h`). While the machine RUNS, the
  capture ending each frame puts a barrier on itself if something arrived
  during the frame. When it STOPS inside a frame, something that arrived
  since the last capture lies in a span no frame covers: the way back is
  closed until it has run on. What arrives while it STANDS STILL closes
  nothing — the pointer crossing the Apple II screen on its way to the
  Debugger changed no past; when the machine then executes with it (a step,
  the first slice of a run) a frame is captured right there, new input
  included, and the barrier put on it (`reconcileOutsideBeforeExecuting`),
  so back stays open down to that point. A step that itself sends a byte is
  reconciled the same way as it ends. And every frame restores the input it
  was captured with: the mouse cards' is in the snapshot; the keyboard's
  (latch, strobe, held keys) and the game port's (paddles, buttons, Apple
  keys) are not, and are kept beside the ring (`keyboardAtFrame_`). A
  replay that stalls, overshoots, reaches the outside or fails the check is
  abandoned: the machine is put back exactly as it was, the stop the
  debugger was showing included, and the ring is emptied only if a medium
  was written. A Step Back measured 0.4 ms here (before the present was
  captured and witnessed on the way in). Known and left: the floppy
  autosave, about a second after a write, empties the ring even under a
  stopped machine — the rewind's own rule, a rewind never spans a capture.

Pinned by `debugger` (`tests/debugger_gates_cases.h`).

**A 6502 developer's panel** *(2026-11-25, French Touch's requests)*. Four
additions, asked for by Grouik while writing his own demos in POM2:

- **Fixed-pitch columns.** The UI font is proportional, so `address  bytes
  mnemonic` lost its alignment. `main.cpp` loads `fonts/DejaVuSansMono.ttf`
  (DejaVu 2.37, same licence as DejaVu Sans) and registers it with
  `pom2::setMonoFont`; the listing, registers, breakpoint and watch lists,
  OS-call trace, source lines and profile table draw inside
  `ScopedMonoFont` (`Pom2Theme.h`) at the current size, so zoom and DPI
  still apply. No mono font found → the UI font, as before.
- **Scrolling.** The wheel moves the listing three instructions a notch,
  Page Up / Page Down a screenful, a "Go to" box takes a hex address or a
  symbol. Any of them stops "Follow PC"; a step or a stop turns it back on.
  Walking BACK through variable-length code is a vote
  (`DisasmNavigation.h`): every start in the 16 bytes before the target is
  decoded forward, and the predecessor most landing chains agree on wins —
  exact on code, a guess on data. The listing now starts three
  instructions above its anchor by the same walk, instead of 6 raw bytes
  above it (which could start inside an operand).
- **Beam H/V.** `BeamPosition.h` reads the beam clock (`Memory::videoNow`)
  through the SAME arithmetic `pushVideoEventLocked` stamps soft switches
  with: V = line (0-191 visible, then VBL to 262/312), H = cycle in the
  65-cycle line (0-24 HBL, then bytes 0-39). It is not a second video model.
  [D] AppleWin @ 7fd7fd7c numbers its debugger's `v:` / `h:` the same way
  by default (hex there; POM2 shows both), and its "abs / rel / part" cycle
  modes are POM2's total / last run / since mark.
- **Cycle counter.** CPU cycles since power-on, "since mark" with a Reset
  button, and the cycles of the last run or step (the counter where the
  machine last stood still, against where it stands now — break at A, Run,
  break at B reads B - A with no click). A counter that went back (rewind,
  snapshot, cold boot) restarts the measure.

Pinned by `disasm_navigation` (the walk and the beam arithmetic); the panel
itself is UI and has no test.

**Beam view, slow motion, Beam Inspector** *(2026-11-25, same requests)*.

- **Beam view** (`Memory::setBeamView`, `MemoryBeamView.cpp`; a checkbox in
  the Beam Inspector — the Debugger's own copy went on 2026-11-27, a
  second box for one switch — off by default, not persisted). The
  display normally paints the last PUBLISHED frame, which lags by up to a
  frame — invisible at full speed, twenty seconds at 0.1 %, and wrong for
  someone stopped mid-frame. With the beam view on, Memory describes the
  tube at this cycle instead, as one synthetic frame in the display's own
  vocabulary: the frame in progress's start state and events; at the beam,
  the switches that turn the current state into what the previous frame had
  at that position; then the previous frame's remaining events. The video
  write log is rolled around the beam's line the same way (a cut becomes a
  key in scan order; a write the beam has not reached is kept out). The
  three accessors the display reads (`getDisplayStateAtFrameStart`,
  `takeVideoEvents`, `videoRewindBegin/To`) return the composite, so no
  painter or pipeline changed. While on, the write log stays armed, the
  idle soft-switch override is skipped and a single step keeps beam-time
  RAM. [F] Two approximations at the beam itself, both below one
  instruction: "now" is an instruction boundary, and RAM changes hands at
  the start of the beam's line rather than at its byte. Settled by a
  cycle-stepped core.
- **Slow motion** (`SlowMotion.h`): 50 %, 25 %, 10 %, 1 %, 0.25 %, 0.1 % in
  the toolbar's speed menu and the palette. A speed is a cycle budget per
  worker tick, so these are the 1x budget scaled, never below one cycle.
  **POM2 is cycle-exact per instruction, not cycle-stepped**: each
  instruction costs its exact cycles and a video soft-switch access lands on
  its own cycle inside the instruction, but the machine advances by whole
  instructions — at 0.1 % a tick is about 20 cycles, a few instructions.
- **Beam Inspector** (`ScreenInspector_ImGui.*`, Tools menu): the
  display's own picture, zoomed, with the beam drawn on it under the beam
  view. **The state is per BYTE, not per line** (`Memory::displayFrame`,
  `DisplayFrame::at(y, column)`): French Touch's DIX flips TEXT, PAGE2 and
  HIRES inside scanlines and mixes text, lo-res, hi-res and the double
  modes in one frame (CC_2015 alone throws TEXT 198 times and PAGE2 150),
  so a hi-res-only, per-line reading explained none of it. Two edges make
  the frame legible at a glance: the LEFT one gives every line its mode,
  its page and a mark when a switch is thrown inside it; the TOP one reads
  one line byte by byte (the line last under the mouse, or the first split
  line) with a mark on each byte where a switch lands. Under the mouse
  (`ScreenProbe.*`, pure): position in that byte's own grid, mode and page
  of THAT byte, byte, bit or text cell, address (aux half named) and the
  value **the beam fetched** (`Memory::fetchedVideoByte`), as a character
  in text. Two saves: the PNG screenshot, and **the pages as fetched**
  (`Memory::captureFetchedPages`, written by `FetchedPagesFile.*`): every
  byte from the page its screen position displayed, holding what RAM held
  when the beam read it — `SCREEN-<stamp>-HGR#062000`, `-HGRAUX#062000`,
  `-TEXT#060400`, `-TEXTAUX#060400` in `screenshots/`, one per page the
  frame used, loadable by the Paint editor and any Apple II tool. The
  colours of the two edges are in the toolbar's *Legend (?)* tooltip.
- **AppleWin's keys** in the Debugger, while it has the focus (and the
  keys are then kept from the Apple II): [D] AppleWin @ 7fd7fd7c,
  `Debug.cpp` `DebuggerProcessKey` — Space step, Ctrl+Space over,
  Shift+Space out; Up / Down move the cursor (Shift: one byte); Ctrl+Down
  run to cursor; Right follows the operand's target, Ctrl+Right sets PC to
  the cursor, Shift+Right and Tab return to the PC; Shift+Left jumps to the
  caller. The listing comes first in the panel and takes its height; the
  tools (assembler, symbols, source, profiler, OS calls) share one tab
  strip below it (see *Layout* below).
- **The header is five aligned rows** — CPU, Video, Memory, Beam, Cycles —
  each behind the same 8-character label. *Video* spells the live switches
  (GRAPHICS/TEXT, HIRES/LORES, PAGE1/PAGE2, MIXED, 80COL, DHGR, 80STORE,
  ALTCHAR), bright when on; *Memory* gives the bank the CPU reads at ZP,
  $0200, $0400, $2000, $C300, $D000 and $E000, yellow when it is not plain
  main RAM or ROM.
- **The machine's own addresses are named with no file loaded**
  (`AppleIoNames.h`): an absolute operand gets a note — `LDA $C055 ; PAGE2
  on (page 2)`, `JSR $FDED ; COUT`, `STA $C404 ; Mockingboard slot 4: VIA 1
  T1C-L` — for the soft switches, the language card, the monitor's entry
  points and vectors, ProDOS's MLI, and the registers of a Mockingboard /
  Phasor or Disk II in the slot they are actually plugged in. The I/O
  entries are descriptions of the action (a developer names switches their
  own way); the monitor names were cross-checked against AppleWin's
  `APPLE2E.SYM`. A symbol file is the program's own vocabulary and wins.
- **Docking.** Four layout presets since 2026-11-29: Emulation, Mini-Apple
  II, **Basic Dev** and **French Touch Dev**. Basic Dev is what "Debug" was,
  with the plain Apple II Screen in front. French Touch Dev, after French
  Touch's AppleWin "SHOW4" and arranged from the owner's capture: the Apple
  II Screen (Beam Inspector a tab behind it) over the Paint Editor opened as
  a read-only split page Monitor; the Debugger (Memory Heatmap a tab behind
  it) over the Watch window. **Mini-Apple II alone sets the window's size**
  (914 x 780 points x the UI scale, not in kiosk): it is a composition, the
  others adapt. The resize is asked first and the layout built on the next
  frame (`miniSizeAsked_`), because the splits take their sizes from the
  dock space as it is when they are built. **The Monitor II frame is
  Mini-Apple II's**: that preset turns it on, the three others off. The paragraph below describes the
  mechanism, which both share. Before that: Emulation, **Mini-Apple II** (the
  screen in its Monitor II frame above its keyboard, storage on the right — the former "Reset to
  default", still `DockLayout::Reset` and `layout.reset`) and Debug; the
  Audio one is gone, nobody used it. **Debug** is two halves and nothing
  else: Beam Inspector on the left (a tab beside the Apple II Screen),
  Debugger on the right, the Disk Library a tab behind it — it opens those
  three, CLOSES every other panel and
  brings both tabs to the front (`MainWindow::selectDebugTabs`, over a few
  frames: the tab bars of freshly built nodes do not exist yet). **Every
  preset shows its own panels and closes all the others** (`showOnly`):
  Emulation keeps Drives, Disk Library and Slot Configuration; Reset adds
  the keyboard. Any panel is one menu click away again. **No preset leaves a window
  floating**: after its own assignments, `applyDockLayout` docks every
  other panel window ImGui knows into the side group (dialogs — no title
  bar, auto-sized, popups, NoDocking — are left alone). The display is
  rendered once per UI frame by whoever shows it first
  (`MainWindow::uploadScreenTexture`): with the inspector's tab in front
  the Apple II Screen window is hidden, and the picture froze. The
  inspector's picture fits its panel by default ("Fit").
- **Speaker SFX editor** (Tools ▸ Sound; `src/sfxbeep/`, shared verbatim
  with POM1; `Pom2SfxHost.*`). POM1's beeper editor: 50 built-in cues, a
  pitch / duration curve, and an assembler export of the table a program
  plays through `$C030`. The bank list fills the window's height. POM2's host previews it with its OWN audio source
  (`SfxPreviewAudio`: pulses to a square wave at the active profile's CPU
  clock), so it sounds with the machine stopped and costs no CPU time.
- **One power-on.** The constructor used to set the machine running, then
  restore the saved profile a few lines later — a second cold boot a few
  milliseconds after the first, which had already begun its beep at the
  NTSC clock: "the sound skips at start-up, sometimes". The worker now
  starts once, at the end of the constructor, on the settled machine.
  And it starts only once the window keeps up
  (`MainWindow::powerOnWhenReady`): the first frames compile shaders and
  upload textures, partly under the state lock, and a worker stalled for
  longer than the speaker's 100 ms lead (`kCatchUpSecs`) let the audio
  cursor overtake the toggles — the beep was purged or re-anchored
  mid-way. Power-on waits for two frames in a row under 50 ms, thirty
  frames at most; command-line actions start it at once, and so does
  the browser build, whose first main-loop turn restores the saved
  session's run mode (a later `start()` set a session saved paused
  running again; caught by `wasm_persistence_smoke.mjs`).
  [F] Diagnosed from the code and the log (one cold boot instead of two);
  not confirmed by ear. Settled by: listening to ten cold starts.
- **Slot Configuration follows the machine**: closed by a switch to a //c
  or a //c Plus, reopened (behind, not in front) by a switch back to a
  machine with slots.
- **A ROM download lands where the machine looks.** A wrong dump of the
  same name in a root searched before the download's destination kept
  winning `findResource`, so "Download missing ROMs" reported "saved 0,
  failed 1" for ever. When that root is writable the dump is replaced
  THERE, the previous file kept as a backup (`RomFetch.cpp`).
- **Follow PC holds.** The box is the user's switch and only the user
  writes it. The wheel, Page Up / Down, Go to, a breakpoint jump and the
  operand's target SUSPEND following (`lookingAround_`) until the next
  step, stop, run or Tab, and the panel says so beside the box; they used
  to untick it. While the machine runs and follows, the wheel is ignored
  (a stray trackpad event froze the listing).
- **Keys.** F8 joins F10 and Ctrl+Alt+F as a window ⇄ kiosk toggle (it
  was the Debugger's step-over, which is Ctrl+Space as in AppleWin);
  Alt+Enter already did it with the pointer captured.
- **Every menu item has an icon**, each checked against the font's own
  character map before it was used (a missing glyph draws a "?").
- **Menus.** File ends with what you keep of the machine — Save BASIC
  listing, then Save / Open session — just above Quit; Copy screen text
  moved to Edit, above the pastes; Rewind sits under Step in Machine.
  **Tools** holds what looks into the machine — Debugger, Screen
  Inspector, Memory viewer, the memory maps (they left View, which is now
  only about the window) — then the two graphics editors, then AI Control.
  In the BROWSER the File menu keeps its session rows first and Devices
  keeps Drives on its second row: `tools/wasm_persistence_smoke.mjs`
  clicks them by position (the CI's WebAssembly job failed on the first
  version of this reordering).
  **Devices** opens with Slot Configuration and Drives, then one submenu per kind
  (Storage, Sound, Input, Printers & serial, Network, Other cards), then
  "Z80 / CP/M cards" (the four Z80 slot cards and the //e's aux-slot
  Premium SoftCard, 2026-11-28), and last "Accelerators": the Zip Chip and
  the FASTChip, hardware that is in no slot and used to sit in Machine. File ▸ Reload ROM is gone: the
  ROM Status panel and the welcome page keep their own Reload ROM button.
  File ▸ Boot HDV is gone too: it duplicated the Disk Library's Boot.
- **Help.** *Welcome* is three steps (put a disk in, the keys that are
  not obvious, where things are) instead of an inventory. *About* states
  the project's rule — the silicon is the reference, every claim graded —
  and names the emulators POM2 stands on (MAME, AppleWin, OpenEmulator,
  AccurApple, apple2js, web-a2e, izapple2, Casso, Virtual ][, MicroM8); it
  used to say accuracy came from "verbatim ports of MAME", which the
  project's own convention contradicts. *Thank you* (`ThanksCredits.h`,
  `MainWindow_Thanks.cpp`) rolls every name like a film's end credits: the
  author's list published with POM2 1.0 on Applefritter, plus the credits
  the repository has gained since. A name is in it because a file here
  says why; an author is named only where a source names them.
- **Report a bug** (`BugReportUrl.h`, `MainWindow_BugReport.cpp`) now
  fills the issue with what the session can say by itself: speed, running
  or stopped, the cards by slot, the disks (file names only, never a
  path), the registers and the bank at the PC, the video switches, the
  memory map, the beam, the GPU and OpenGL version, the window and its
  scales. The URL carries what fits in 2000 characters, most useful
  first; the FULL report is copied to the clipboard on every platform.
- **The Debugger fits half a window.** Its header rows are runs of tokens
  that wrap under their values, its buttons wrap, the listing takes the
  whole width (an operand's note needs it), and breakpoints and watches
  fold under it with their counts in the header, like the other tools.
- **Layout** *(2026-11-29, ergonomics pass)*. **Debugger:** ONE command row
  (`drawControls`, which ends with `drawNavigation`): the run state in a
  fixed-width slot (Running / Stopped / Halted), the six verbs as icon
  buttons whose tooltips name the action and its key (Run/Stop
  `ICON_FA_PLAY`/`PAUSE`, Step `FORWARD_STEP`, Step Over
  `ARROW_ROTATE_RIGHT`, Step Out `RIGHT_FROM_BRACKET`, Step Back
  `BACKWARD_STEP`, Run Back `BACKWARD`), Rec, Run To Cursor, Follow PC, Go
  to, Keys (?); each item wraps (`sameLineOrWrap`) only when it does not
  fit. A suspended Follow PC shows a dash (`ImGuiItemFlags_MixedValue`),
  and its "(looking elsewhere: Tab = back to PC)" note appears only where
  the row has room for it and the rest — appearing on a wheel turn, it must
  not wrap the row and move the listing under the pointer. `drawStopBanner` draws a line only when there is a reason (a hit, a
  halted CPU): the reason, then the bank, the access bank and the beam on
  the same line while they fit. The listing's height is `avail` minus what
  sits under it THIS frame — two rows for the Breakpoints header and the
  tool strip, the breakpoint list's 200 px when open, the open tool's
  measured height (`toolHeight_`, written as it is drawn) — floored at ten
  lines (eight of code), below which the window scrolls. The open states
  are read when the frame begins (`TreeNodeGetOpen("###bpwatch")`,
  `toolTab_`), so a click under the listing takes effect on the next frame,
  the one sized for it. The tools — Assemble, Symbols, Source, Profiler, OS
  calls — are one strip of `TabItemButton`s (`drawTools`): a real ImGui tab
  bar always has a tab selected, and the tools must be able to be all
  folded; the open one wears the selected tab's colour and draws in a child
  of its own height. **Beam Inspector:** one toolbar row — Beam view and
  its colour, *Zoom [Fit][factor]* (greyed, showing the fitted factor, while
  Fit is on), Next line / Next frame / VBL, Switches, the PNG and
  pages-as-fetched saves as icons, *Legend (?)* (the swatches, in a
  tooltip) — then the Beam line with "top edge: line N", then Pixel and
  Memory on one line when the panel is wider than the longest line either
  can print (decided from the width, never from the mouse: the picture must
  not move when the pointer enters it), else two.
- **Scripting the window** for a check by eye: `$POM2_UI_COMMANDS` runs
  command-palette ids once after start-up (`layout.debug`, `speed.slow.1`),
  the companion of `$POM2_WINDOW_SHOT`.

Pinned by `beam_view` (soft switches, video RAM, VBL, a switch inside a
line, the fetched pages and their files, the probe, the slow budgets). The
keys and the panels' layout are UI: checked by eye on DIX (menu, Unlimited
Bobs, Crazy Cycles 1 and 2) through `$POM2_WINDOW_SHOT`, not by a test. `--beam-view` turns the view on from the command
line (pinned `cli_kiosk`).

**Seeing POM2's own window** (`WindowCapture.*`). A development aid: with
`$POM2_WINDOW_SHOT=/path/shot.png` set, creating `/path/shot.png.request`
makes POM2 write the frame it just drew — every panel included — to the PNG
and remove the request file. It reads the frame back from OpenGL, so it
needs no operating-system capture permission (macOS Screen Recording is
not granted to an automated session). Open panels through their
`show_*` keys in a scratch `state.cfg` (`HOME=<scratch>`). Off and free
when the variable is not set; not built for the browser.

**The listing follows the CPU's instruction set** *(2026-11-01)*. Apple's
65C02 is the NCR part: [B] //c Technical Reference, Appendix A (NCR 65C02
data sheet), the `$x3/$x7/$xB/$xF` opcodes are "NOPs (reserved for future
use)", one byte, one cycle — which `M6502` already runs. The disassembler
and the assembler decoded the Rockwell/WDC superset (RMB/BBR/WAI/STP)
regardless, so a listing's length disagreed with the PC's advance on every
such byte. `pom2::Cpu6502Set` {`Nmos6502`, `Ncr65C02`, `Superset65C02`}
comes from `M6502::instructionSet()`, which derives it from `ncrDispatch()`
— the same condition `applyDispatch` uses, so the rule exists once; a
TransWarp's own 65C02 (`cmosSubstitute_`) still decodes the superset. The
Debugger panel and the Memory viewer pass `cpu.instructionSet()`; the old
`bool` overloads keep meaning the superset. Pinned by `disasm_cmos`,
`assembler6502` and `debugger` (listing length == PC advance for all
34 opcodes). `docs/audits/parite-ow65c02-2026-11-01.md`.

Breakpoints, register predicates, single-step, frame-aware step-over/out,
run-to-cursor, bank-qualified symbols, per-bank/PC cycle profiling and a
256-step register history. [Bank identities and source maps](docs/debugger-banks.md)
describe the panel syntax and supported physical mappings.
The panel serves both application development and POM2 diagnostics.

The 2026-10-17 additions follow actual RTS/stack frames: inline ProDOS and
SmartPort arguments do not have a PC+3 return target. A temporary restoration
of SP while a callee examines inline data is not mistaken for a return.
Recursion, stack wrap and interrupts around RTS are covered by `debugger`.
The frame loop also rechecks run mode between chunks, so a one-shot stop
cannot detach itself and then run the rest of a browser frame.

Symbols accept `0800 NAME`, VICE/cc65 `al 000800 .NAME`, `NAME = $0800` and
`NAME EQU 0800`. Import is transactional, bounded to 4 MiB and 65536 labels;
addresses beyond 16 bits are rejected. Labels appear in the listing and can
be used in breakpoint entry. Conditions compare A/X/Y/P/SP/PC with
`==`, `!=`, `<`, `<=`, `>` or `>=`.
The panel's comparison value is hexadecimal and predicates use unsigned
register values; one condition is stored per address/bank. Symbols are
case-sensitive, and a successful import replaces the prior table.

Profiling/history are opt-in and keep the hook attached while enabled.
Completed-step hooks exist only on the debugged CPU loop. Profiling includes
IRQ/NMI-entry-only steps and separates physical banks at the same 16-bit PC;
history records the pre-step code bank and post-step registers. Explicit
stepping uses the same attribution without changing step cycle/IRQ timing.
The UI requests the twenty entries with the largest accumulated cycle counts;
the underlying profile retains the other visited addresses as well. Disabling
profiling/history pauses collection without clearing the retained results.
A reset/rewind clears measurements, while user breakpoints/conditions survive.
The Source panel imports bounded `.p2map` ranges and reads source outside
`stateMutex`. A cc65 `.dbg` is converted first (`Cc65DebugInfo.h`, header-only
like the two importers it feeds): per-byte ownership — C line over assembler
line over macro body, narrower span on a tie — run-length encoded, because
`DebuggerSourceMap` refuses overlapping ranges; labels go to `DebuggerSymbols`
with ca65 scoping (`draw::loop`, `start@loop`), equates dropped, a name clash
skipped instead of failing the import. An ACME report listing (`acme -r`) is
converted the same way (`AcmeReport.h`, header-only), recognised by its
`; ******** Source:` banner rather than an extension. [B] Its format is read
from ACME's writer (`input.c` `report_srcchar` / `report_printline`,
`output.c` `report_binary`; meonwax/acme mirror `99fae48b` = 0.96.4, svn
trunk r517) and run on ACME 0.97: `%6d  %-4s %-19s` then the line's text,
the address being the OUTPUT BUFFER's (`write_idx`), never the `!pseudopc`
one, and at most eight bytes shown before `...` — no continuation rows.
So a `...` row owns its nine known bytes plus, at a lower rank, the run on
to the next listed address unless a `*=` / `!skip` line intervenes;
`!pseudopc` blocks are followed by their braces and relocated by the block
address minus the buffer address of their first byte, the address evaluated
with literals, earlier `NAME = value` rows and the labels loaded in Symbols
(a block it cannot evaluate is left out and counted, not placed at its
storage address); banners keep a context stack (`Source:` naming an open
file is a return to it; trunk's `macro from` / `back` / `done`, where
`back` after a loop inside a nested macro is ambiguous and resolved toward
the outer one). The report's line texts are kept as the Source pane's
fallback when a file is not on disk. Pinned by `acme_report` (real ACME
0.97 output, trunk-shaped banners, truncations and hostile run-ons).
Variable inspection remains separate work.

`Debugger_Assembler.cpp` patches one numeric instruction through `memWrite`
while stopped, entirely below `$C000`; it does not resolve debugger symbols
or advance the CPU's PC. `assemble6502` uses `Opcode6502` for the active
NMOS/CMOS table, chooses zero-page/absolute forms from operand width and
computes branch displacements from target addresses. The patch calls
`noteTimeJump` and clears rewind history. See the
[assembler syntax and panel workflow](docs/debugger-banks.md#assemble-instruction).

Before it, every parity hunt paid for a throwaway trace / dump / probe binary
because there was no way to stop a running machine and look at it (the
2026-08-22 audit counted 24 of them, 5 535 lines; history: CHANGELOG).

**Layering.** `M6502.h` declares `M6502DebugHook` with a pre-instruction stop
callback and a completed-step callback; `Debugger` implements it without
introducing a dependency from the CPU onto the concrete debugger.
`EmulationController` owns the debugger and run-control operations;
`Debugger_ImGui` owns panel interaction and display. The panel takes a state
snapshot under the controller lock, then renders from that snapshot. Source
and symbol file reads happen outside the lock.

**Where the stop happens.** `runCpuSlice` is the single funnel both drivers
(the worker thread and the WASM RAF tick) go through, so the check lives there
once instead of in each. The worker's inner loop re-reads `mode` at the top of
every iteration, so parking inside the funnel stops the machine within one
4096-cycle chunk. If a DMA claimant releases the bus before exhausting the
chunk, its consumed cycles are retained and the remaining budget enters this
same 6502 path, including hook/hit reconciliation and stop publication.

**A breakpoint stops BEFORE its instruction.** The hook is called with the PC
still on the instruction, which has not run. That is the difference between a
register dump showing the state going *in* and one showing the state coming
*out*, and only the first is useful. It has a second consequence that is easy
to get wrong: resuming has to grant the current PC one instruction of amnesty
(`armResumeFrom`), or Run re-triggers the same breakpoint forever and the
button looks dead. The amnesty is spent when that instruction EXECUTES
(`onStepCompleted` at its pc), not when it is offered *(2026-11-06, DBG-1)*:
an IRQ/NMI taken at that boundary runs its handler first and the instruction
is offered again after the RTI, and spending it on the first offer re-stopped
Run at the same breakpoint having executed nothing — for ever, with a
level-triggered IRQ still asserted. The mirror of the `stepSkipFirst_` fix.
Pinned in `debugger` (`testResumeAmnestySurvivesAnInterrupt` and the bank
cases).

The `debugger` test pins both. "Check before the instruction at PC" and
"check after the previous instruction" differ in one place only: a
breakpoint on the entry PC of a run (run-to-cursor on the current line, a
loop re-entering its own head) — so the test breaks on `kStart`, and a hook
moved after `step()` fails it.

**Cost when nobody is debugging: none, measured.** `M6502::run` picks between
two loops once per *call*, so the un-armed cost is one branch per 4096-cycle
chunk. `syncDebugHook()` keeps the hook detached until something is armed.
Three `pom2_bench` workloads, identical RAM hashes, no measurable change —
docs/PERFORMANCE.md § 8.

**An idle hook is detached at the next run slice** *(2026-09-07)*. "Keeps the
hook detached until something is armed" was true only of the paths that call
`syncDebugHook`. `M6502::step` gates its interrupt-entry split on
`debugHook_ != nullptr`, **not** on "is anything armed" — the split changes how
the entry's 7 cycles reach `memory->advanceCycles` (two small advances instead
of one sum), and that moves the sub-instruction phase every lazily-synced
peripheral derives from: Mockingboard/Phasor T1, the Disk II LSS, the video
beam. A step-over or run-to-cursor attaches the hook, and the transient that
armed it is dropped by `setMode(Mode::Stopped)`, which deliberately does not
re-sync (it must not take the lock). So after **one** step-over plus Run the
machine kept a debugged CPU for the rest of the session, with nothing armed
and the interrupt phase perturbed — the phase OLDSKOOL races against.
`EmulationController::runCpuSlice` now reconciles instead:
two relaxed loads per 4096-cycle chunk, running exactly once per transition
(afterwards the hook *is* null), and covering every resume path — toolbar
Play, Machine ▸ Run, the palette, the kiosk menu — instead of only the
debugger panel's. Pinned by `debugger` and `mockingboard_t1_irq_phase`.

**Write watchpoints, and the trick that made them free** (2026-08-23). The
naive tap — one pointer test at the top of `memRead`/`memWrite`, call a sink
when it is set — measured **+13.4 % / +16.5 % / +9.2 %** and was thrown away
(PERFORMANCE § 8.2). What shipped instead adds *nothing at all* to the fast
path, because it does not test for a watchpoint there: it **removes the
address from the fast path**. `memWrite`'s hot case already consults a
per-address `writable[]` byte, so arming a watch clears that byte and the
write falls into `memWriteSlow` on its own. The slow path reports the access
and performs the write using the REAL permission, shadowed beside the armed
bit in `Memory::writeWatch_` (empty, and allocated, only while somebody is
debugging). Measured on three `pom2_bench` workloads with identical RAM
hashes: no change — PERFORMANCE § 8.3.

Three things that design has to get right, all pinned by `debugger` cases 7-9:

* **The write must still land.** A diverted address is write-protected as far
  as `writable[]` is concerned; forgetting the shadow would silently corrupt
  the machine under the debugger's nose rather than merely failing to stop.
* **The diversion must not invent permission.** A watch on a ROM address
  reports the access and still drops the write, and `markRomRegion` — which a
  profile switch calls while a watch may be armed — updates the shadow, not
  just `writable[]`.
* **A state restore must ignore it.** `restoreMainRam` skips non-writable
  cells so a snapshot cannot clobber the ROM mirror; it consults
  `ramWritable()` so a watched byte is not the one cell a rewind silently
  refuses to restore.

$C000 and above needs no diversion at all — those writes already reach
`memWriteSlow` — so soft switches, slot I/O and the language card are watchable
for free. An unqualified watch fires for any physical bank mapped at its
address; a bank-qualified watch filters the resolved access bank, including
the `ignored` bank for disabled Language Card writes. It fires on the access,
including a write the machine then drops. Memory reports the bank before
soft-switch side effects can change the mapping.

`Memory` reports through `MemoryWatchSink` (`MemoryWatchSink.h`), a two-line
interface, rather than calling `Debugger` directly: `Memory.cpp` is linked into
two dozen test binaries and a benchmark, and none of them should have to pull
the debugger in behind it. The arm / disarm bookkeeping for both halves lives
in `MemoryWatch.cpp` (linked beside `Memory.cpp` everywhere, like
`MemoryProfile_IIcClass.cpp`): a concern of its own, and `Memory.cpp` is a
god-object the file-size ratchet refuses to grow. The two hot-path pieces stay
where they must — the `writable[]` test in `memWrite`, and the `memReadSlow`
report wrapper in `Memory.cpp`, whose slow body is force-inlined into it.

The stop lands at the first instruction boundary AFTER the access, which cannot
be un-done — so `Hit::pc` (latched by `onInstruction` as `curPc_`) names the
instruction that *wrote*, while the machine's live PC is the instruction after
it. Both facts are in the stop banner.

**Read watchpoints** (2026-08-23) work by a coarser mechanism, because
`memRead`'s fast path has no per-address table to hide a watch in. One flag,
`Memory::readDivert_`, is true while ANY read watch is armed; while it is,
every read falls through to `memReadSlow`, which performs the read and then
reports the watched ones (`Memory::readWatch_`, one byte per address, empty
until the first arm). The flag is never *tested* on the fast path — a test
there measured +7.2 % — it is folded into three derived bytes that replace
tests the path already made (`plainRead_` for `!iieMode || testMode`,
`iieFastRead_` for `!bankTrace_`, `romFastRead_` for `!iicProfile_`), kept
current by `refreshReadFastFlags()` at every writer of a source flag. Un-armed
cost: none (+0.0 % / −3.0 % / −0.5 %); armed: every bus read out of line,
+11 % to +55 % depending on the workload, paid only while armed. Numbers and
the two traps (the flag test, the un-inlined slow body) in
[PERFORMANCE § 8.5](docs/PERFORMANCE.md). A read watch fires on the bus
ACCESS after the read, opcode fetches included — a watch on `$FBB3` answers
"who checks the ROM ID byte" — and soft-switch reads included, with their
side effects, as on the real bus; the memory viewer uses `snapshotCpuView`
without bus side effects and never fires a read watch. The panel offers
R / W / RW and defaults to W, which is free in both
states. Pinned by `debugger` cases 10 (stop, reader named, value carried,
opcode fetch, soft switch, disarm reopens the fast path) and 11 (an unwatched
read under an armed watch does not stop).

**Two run-control fixes** *(2026-09-08, bug hunt #9)*. **Step Over decodes
the CPU's own view**: `debugStepOver` reads `peekCpuView` — the same
side-effect-free view the Disasm panel lists from — never `peekMainRam`,
since the CPU often fetches from Language-Card RAM, aux under RAMRD or a
RamWorks bank. **`peekCpuWriteTarget` resolves the language card through
its write latch** *(2026-09-09, bug hunt #13)*: the card has two
independent latches and every reset leaves writes enabled with ROM still
mapped for reads (Sather fig. 5.13, MAME `apple2e.cpp:1227-1232`); the
Memory Viewer's undo record is built from this function. The RAM half of
the decode is one function, `Memory::languageCardRamPeek` (bank at `$D000`,
the shared 8 KB, main vs the ALTZP trio), used by both the read path and the
write target;
`pom2_bench` within ±0.8 %, hashes identical. Same pin. **Every reset verb drops the latched hit**: `hit_`
survived `hardReset` / `softReset` / `coldBoot` / `bootFromSlot`, so the
next Run consumed it through `debugResume()`'s one-instruction amnesty at
the *post-reset* pc — "break at the entry, then hit Reset" skipped that
breakpoint, and missed it outright when the entry runs once. The four
verbs call `clearForTimeJump()`, which is what a rewind already did for the
same reason. Pinned in `debugger` (`testStepOverDecodesTheCpuView`,
`testResetClearsTheLatchedStop`).

#### Interrupt load per frame (`InterruptLoad.h`)

The share of each video frame spent inside IRQ/NMI handlers, fed by the
debugger while profiling is on and shown under the profile table. The idea
is French Touch's: their AppleWin fork (branch `extended_debugger`, commit
`2e8e150f95`, 2020-10-22) drew the same bar, but the guest had to bracket its
own code with writes to `$C066-$C069` ("FT Monitoring Card"). POM2 follows
the handler instead, from `M6502DebugHook::onInterruptEntered` to the step
where SP climbs back to its pre-entry level, so an unmodified disk measures.
Each instruction is charged whole to the video frame it starts in
(`Memory::videoCycleAt`, the beam's clock); the share's denominator is the
CPU cycles that frame ran. Nothing on the fast loop. Pinned by
`interrupt_load`: one IRQ per frame into a handler of exactly 5N + 14 cycles,
every completed frame must report exactly that.

#### Memory heatmap (`MemoryHeatmap`, `MemoryHeatmapView`, `MemoryHeatmap_ImGui`, UI-022)

Tools ▸ Memory Heatmap. The tool is fenarinarsa's (Cyril Lambin), written
into French Touch's AppleWin fork in 2020 — github.com/Fr3nchT0uch/AppleWin,
branch `extended_debugger` (v1.29.15v100FT), **read at commit
`52ddd0214ad269fc9838572ec0cbf1c9563b8601`**: `source/Debugger/Debugger_Heatmap.cpp`,
`source/CPU/cpu_heatmap.inl`, `source/MonitoringCard.{h,cpp}`,
`IOWrite_C06x` in `source/Memory.cpp`; its help page is `help/dbg-extended.html`.
Upstream AppleWin carries only the empty stubs of `cpu_heatmap.inl`
(`// todo`), never the tool. GROUiK asked for it on 2026-11-27; the owner
asked on 2026-11-28 for it to be exhaustive against FT, easier to use,
calm to look at, and able to pin down one byte.

**What comes from AppleWin FT, kept as it draws it** ([D] FT @ 52ddd021).
One 256 × 256 map per 64 KB bank, one pixel a byte and one row a page, MAIN
and AUX side by side, **$0000 at the bottom** (a toggle gives a hex dump's
order). Writes red, reads blue, executions green, each fading with age, over
a background lit by the bits set in each byte (FT's `popcount` table: 0 for
$00, else `(7 + bits) << 2`). The language card's $D000 **bank 1 in the
$C0-$CF rows**, bank 2 in $D0-$DF — where AppleWin keeps bank 1, and where
POM2's own `Memory::lcPhysical` / `auxPhysical` keep it. Beside each map,
FT's rails: **blue where the CPU reads now, red where it writes now, both
mixed**, and **white on the pages the video shows** (text / lo-res 1 or 2,
hi-res 1 or 2, in AUX too for 80 columns, DLGR and DHGR; 80STORE shows
page 1). And FT's two bars under the map, driven by its "Monitoring Card".

**FT's "Monitoring Card" — four write-only soft switches** (`CycleMonitor.h`).
There is no card: `IOWrite_C06x` sends four addresses to `CMonitoringCard`.

| Write | Effect | FT draws |
|---|---|---|
| `$C067` | start a section | section bar: ≤ 1 frame green `0x0000DD00`, width ∝ cycles / frame; ≤ 4 frames orange `0x000077FF` on a 4-frame scale, a tick at each frame; else red `0x000000FF` on an 8-frame scale (Win32 COLORREF is `0x00BBGGRR`) |
| `$C066` | stop it | |
| `$C069` | start the IRQ span | IRQ bar: light blue `0x00FF7000` ∝ the last span / frame |
| `$C068` | stop it | |

French Touch's demo code brackets its frame work with them. POM2 reads the
protocol by **observing** the write in the heatmap's own sink
(`MemoryHeatmap::noteHeatWrite`, one compare; writes from $C000 up already
take `memWriteSlow`, and the sink exists only while the window is open, so
nothing was added to any path that runs with the window closed). The machine
is untouched: `Memory::softSwitchAccess` drops every write to $C060-$C06F,
and a READ of $C066 / $C067 stays the paddle read it is (pinned). No other
POM2 claimant takes those writes (FASTChip $C06A-$C06F, Zip Chip
$C05A-$C05F; $C068 mirrors the cassette input on READ only). Figures kept:
last / min / max / mean / count for sections and IRQ spans, the IRQ cycles
closed inside the last section, a 120-span history, stops with no start.
Drawn as FT draws them under the map (with the numbers beside: cycles, % of
a frame, lines = cycles / 65) and in figures in the side panel's *Cycle
monitor*. POM2's own **interrupt load per frame** stays beside it: it is
measured differently — from each interrupt's entry to the RTI that restores
the stack (`InterruptLoad`), every handler, every frame, with no marker —
while FT's IRQ bar shows only the last span a program brackets.

**Where POM2 differs from FT, and why.**

| | AppleWin FT @ 52ddd021 | POM2 |
|---|---|---|
| When it records | only in the debugger's stepping modes (`Cpu6502_debug`; G / GC / GG) | whenever the window is open, at full speed |
| Fade clock | `0x1FFFF` instructions (`Heatmap_X` bumps the clock) | emulated frames (the beam's clock, `Memory::videoNow() >> 8`), a slider 1-1500: reads the same at 0.1 %, at x4 and under an accelerator (the CPU counter aged a //c+ four frames a frame until 2026-11-29) |
| Fade curve, colours | linear; pure red / green / blue **ORed** over the grey: `r = W \| bg`, `g = X \| B>>1 \| bg`, `b = B \| bg` | `heatview::Palette::Ft` does exactly that (pinned bit for bit, kept as the reference; not offered in the window since 2026-11-28). POM2's palette softens the hues and ADDS them (two kinds mix), keeps an 18 % floor so a fading byte stays visible, draws FT's grey at ~60 % with a cool tint, and flashes the freshest accesses toward white; a short glow (below) |
| Execution | the opcode byte only (operand fetches bypass the `READ` macro) | every byte of the instruction; its own fetches are not data reads |
| Banks | MAIN + AUX (no RamWorks) | + every RamWorks bank (a plane allocated on its first access), + a **ROM & I/O** column ($C000-$FFFF by CPU address) on the same rows, at the far right (MAIN, AUX, then ROM & I/O) |
| $D000 bank 2 vs ROM | mixed in the $D0-$FF rows | apart: the LC's banks in MAIN/AUX, the ROM in its own column |
| Who | every access; a Z80's reads / writes as the 6502's | the debugger's own pokes left out (`Memory::setUnattributedAccess`); a card's processor holding the bus is **DMA, amber** |
| Rail sampling | one address per region: $0000 ($00-01), $0200 ($02-03, $08-1F, $60-BF), $0400 ($04-07), $2000, $4000, $C000/$D000 ($C0-CF lit for LC bank 1), $D000, $E000 | `Memory::debugBank` for every page — the same answer region by region, exact where a region is split |
| Rail placement / colours | MAIN's on its right, AUX's on its left, facing; read `0x00FF7000`, write `0x000000FF`, ORed | right of each column; FT's colours with the FT palette, POM2's hues otherwise |
| Aux text rail | `(TEXT && 80COL) \|\| ((GR \|\| MIXED) && DHIRES)` | `80COL && (TEXT \|\| MIXED \|\| (GR && DHIRES))`: mixed-mode 80-column text is lit, DHIRES without 80COL is not — what POM2's display reads |
| Aux hi-res rail | DHIRES | DHIRES and 80COL, as POM2's display reads it |
| Monitor stamps | `g_nCumulativeCycles` as it stands — `IOWrite_C06x` does not call `CpuCalcCycles(nExecutedCycles)` first, as AppleWin's own handlers do | the write's own bus cycle (`Memory::accessCycle`): two stores 55 cycles apart read 55 (pinned) |
| Monitor frame | `NTSC_GetCyclesPerFrame()` (17030) on every machine | the machine's frame (17030 NTSC, 20280 PAL), in **video** cycles so an accelerator does not inflate the share |
| Stop with no start | measured from a stale start | counted apart, not measured |
| IRQ "total" | `elapsedInterruptCyclesTotal`, reset by each IRQ START — always the last span | the IRQ cycles closed inside the last section |
| Split view ("SHOW3/SHOW4", an extra pane on TEXT1 / HGR2 / DHGRX…) | the heatmap shares a 4-pane split view | not here: the same job is the HGR Paint editor's *Monitor* box (TEXT / GR / HGR / DHGR / DLGR, page 1 / 2, or the page behind the one on screen — FT's "X" pages) and the Beam Inspector's "hi-res page as fetched" |

**Recording** (`MemoryHeatmap.h`). Per physical byte of each plane: the stamp
and the count of its last read, write, execution and DMA access, and for
reads and writes the PC and bank of the instruction and the bank of the
access (~2.8 MB a plane). `HeatData::locate(addr, bank)` files an access
under its plane and physical offset from `Memory::debugBank`'s answer;
`cpuAddress(plane, phys)` is the inverse (pinned over every plane), which is
what a breakpoint armed from the map uses. The ROM & I/O plane's bank is
*any*: the plane holds every bank that answers at `$C000-$FFFF` (`rom0` /
`rom1`, a card's ROM, a card holding INH, the dropped writes), and no one
qualifier covers it — `rom0` would miss a //c's other bank, and a BPMW would
never fire (a write there is `ignored` or language-card RAM, never `rom`).
So a breakpoint armed from that column is on the address alone, and at
`$D000-$FFFF` it also stops on the language card's RAM; its tooltips and
the status message say so (2026-11-29). Memory reports every read and
write, the Debugger every instruction about to run (`noteHeatExec`, with
the bank it already resolved, offered only **after** the breakpoint
decision), every retirement and interrupt entry, and the DMA span; a write
to $C066-$C069 also goes to the `CycleMonitor`. **Executed means it ran**:
the offer only names the instruction (who makes the accesses, which bytes
are its own fetches); its bytes are marked executed when it retires, and an
interrupt taken in its place drops the offer (it is offered again after the
RTI). Offered before the stop decision and marked on the offer, an
instruction stopped at a PC breakpoint counted twice once resumed, and
every IRQ added a phantom execution to the instruction it pre-empted. A
hook that reports no retirement (`pom2_bench`'s) has each offer committed
by the next. A clock that goes back (rewind, snapshot) clears the map and
the monitor. **Clear** zeroes MAIN, ROM and AUX 0 in place and *releases*
the RamWorks planes (they come back on their next access): with an 8 MB
RamWorks all touched, filling 130 planes was ~357 MiB written with the
lock held, on the CPU thread after a rewind. `HeatData` is copyable, but
**Freeze** copies only the planes drawn (`copyPlanesInto`, its memory
allocated and touched with the lock released) — the monitor's figures too —
while the machine and the recording go on: the columns, the inspector, the
hottest list and the range summary read nothing else; a column moved to
another bank while frozen shows that bank empty.

**Free while not drawn.** `EmulationController::setHeatSink` attaches it on
the frame the window is drawn and detaches it on the frame it is not: closed
(the recording is freed), collapsed, a dock tab behind another (ImGui's
`Begin` returns false) or kiosk mode (the panels are not drawn;
`MainWindow` calls `MemoryHeatmap_ImGui::suspend`). Not drawn but open, the
recording is kept detached and **cleared when the window shows again**: it
stopped at the detach, and a map with a hole in it must not pass as live (a
frozen picture stays frozen — it says so). Before 2026-11-29 only closing
detached: a collapsed window or a hidden tab kept every access diverted,
~3.5x the CPU's cost, for nothing drawn. The panel is drawn every frame for
that edge; the MainWindow destructor detaches too.
Attached, it diverts every access through the mechanisms the watchpoints
already use, so the hot paths are unchanged: `readDivert_` is folded into
memRead's three gates (Memory.h § Read watchpoints) and `writable[]` is
cleared below `$C000` so memWrite's own test fails (§ Write watchpoints;
`ramWritable()` then reports RAM below `$C000` as writable). Every restore
path of `writable[]` — a write watch disarmed, the aux shadow, the video
write log, the heatmap itself — leaves a byte diverted while any of the
others still holds it (`writeHeldDiverted`). `memReadSlow` /
`memWriteSlow` hand the diverted accesses to `MemoryWatch.cpp`
(`noteDivertedRead` / `noteDivertedWrite`). Closed: hashes identical
(`pom2_bench` `ram=` with and without `--heatmap`; `check_bench_identity`
4 workloads identical). **Open**, M1, medians of five, 300 frames:
2026-11-28 morning, a quiet machine — //e with rendering 0.030 s → 0.105 s
(3.5×), ][+ without 0.024 s → 0.099 s (4.1×); 2026-11-28 afternoon with the
monitor, load average 13-19 from other builds — 0.047 s → 0.157 s (3.3×)
and 0.039 s → 0.154 s (3.9×): the same ratio, ~30-49× real time.

**The window** (`MemoryHeatmap_ImGui.cpp` the window and the map, `_Paint.cpp`
the textures, `_Toolbar.cpp` the toolbar / Go to / keys, `_Status.cpp` the
status line / minimap / monitor bars, `_Panel.cpp` the inspector and the
rest, `_Grids.cpp` the magnified grids; the drawing rules in
`MemoryHeatmapView`, GL-free and pinned):

* **One toolbar row when the window is wide, as many as it needs when not**
  *(2026-11-29: tool windows open docked in a ~490 pt side column, where
  the single row lost everything after the fade slider)*.
  `heatview::wrapToolbar` (widths in, rows out; pinned by `memory_heatmap`
  § 12 from 344 to 2400 px at 100 % and 150 %) keeps seven groups whole —
  the mode pair, the four kind chips, the six "what is shown" chips, the
  fade, Clear / Freeze / PNG / View, Go to with Back / Forward, Fit — and
  moves a group that does not fit the room
  left to the next row; first the Go to field shrinks (14.6 em → 8.5 em),
  also to keep Fit beside it; only a group wider than a whole row (the four
  chips at 150 % in 360 pt) splits between its items. Go to and Fit sit at
  the right edge of their row, as on the single row. The fade and Go to
  widths follow the UI scale. The map starts under the last row (the
  toolbar sets the cursor there). In the footer the section / IRQ figures
  shorten by whole figures ("cycles · % of a frame · lines · scale", then
  "cycles · % · lines", "cycles · %", "cycles", then only the bar) and the
  hint by whole phrases down to "wheel zoom · drag pan · click select ·
  right-click menu" — never a cut word. Recent / Cumulative as a segmented control; the four
  kinds as coloured chips that are also the legend (Write red, Read blue,
  Exec green, DMA amber — click to hide); the fade; Clear, Freeze, PNG; a
  **View** popup with everything else (banks — MAIN, AUX, then ROM & I/O, the
  column order — and the RamWorks bank, regions, labels, rails, $0000 at the
  bottom, fill, minimap, loupe, inspector); Go to with Back / Forward and Fit
  on the right. The loupe and the inspector are **off by default** (owner,
  2026-11-28: the status line already says what is under the pointer).
  There is no "Look" section (owner, 2026-11-28: not useful): the palette is
  POM2's, the background FT's bits set, trail and glow on — a saved choice
  from before is ignored on load (`MemoryHeatmap_ImGui::setOptionsText`);
  FT's exact palette stays in `MemoryHeatmapView`, pinned as the reference.
  All of it persists as one settings value, `memory_heatmap_options`
  (`heatview::optionsText`; a string saved before a word existed loads with
  its default — pinned).
* **Drawing below a pixel a byte: max-pooled, alias-free.** At the fit a
  byte is ~1 × 2.5 px. Nearest sampling dropped or doubled bytes (an
  isolated access could vanish) and turned POM2's `00 FF` power-on fill
  into a moiré. Now (`heatview::heatCells` → `maxPool` → `compose`): each
  byte's per-kind level and background are computed once; below 1 px the
  map is pooled to exactly one texel a screen pixel — **per kind the hottest
  byte of the pixel wins** (an integer partition: every byte lands in one
  pixel), while the background, which is texture and not heat, is
  box-filtered over at least two bytes (the Nyquist width); from 1 to 3 px
  a byte the texture is native and the background low-passed `[1 2 1]/4`
  (`smoothBackground`). Fresh accesses (the top fifth of the fade) **glow**:
  a quarter-resolution max-pooled texture sampled linear and added over the
  map (an ImGui draw callback sets `glBlendFunc(GL_SRC_ALPHA, GL_ONE)`, then
  `DrawCallback_ResetRenderState`). The map and minimap are drawn through
  the backend's `DrawCallback_SetSamplerNearest`: since the 2026-04 OpenGL3
  backend binds a LINEAR sampler object, a texture's own `GL_NEAREST` is
  ignored on GL 3.3+.
* **Calm.** A dark neutral canvas; FT's grey dimmed; region names faint
  until the pointer is in the region (then its full name and outline); titles
  over the visible part of their own column (they used to clamp to the
  view's edge and read "ROM & I/O" above MAIN once zoomed); the empty rows of
  the ROM column say so once, quietly — when the grids below do not fill them.
* **What is shown, chosen** *(2026-11-29, owner's request: "only the zero
  page")*. Six independent choices — the columns **MAIN, AUX, ROM & I/O**
  and the magnified pages **I/O, zero page, stack** — as six chips in the
  toolbar (`MAIN AUX ROM | I/O ZP Stack`, lit = shown, a group of their own
  in the wrapped toolbar; banks grey-blue, pages teal; AUX greyed on a ][ /
  ][+) and the same six boxes in the View popup (replacing its three
  "Banks" boxes; the RamWorks bank choice stays). Any combination; the last
  one shown refuses to go (before, unticking every bank silently showed
  MAIN — `shownPlanes` still falls back to MAIN if the only choice is AUX on
  a machine without one). **What is ticked fills the window**
  (`heatview::layoutFor` → `makeLayout(planes, bottomUp, pages, view)`,
  pinned by `memory_heatmap` § 13 over all 64 combinations at three view
  sizes): the columns side by side as always; the pages under the ROM & I/O
  column when it is shown (stacked, its width); in **a column of their
  own** at the right when it is not (stacked, full height); and with **no
  column at all** over the whole canvas — the canvas then takes the view's
  shape (`width = 256 × w / h`) so the fit fills it, and
  `layoutMagGridsAlone` puts the pages side by side or stacked, whichever
  gives the larger cells, a cell never taller than wide and at most twice
  as wide as tall (wider than that, the grid narrows and centres). Pages
  alone, the cells are large: the zero page and the stack show each byte's
  value (the map's `valueFits` / `drawCellValue`), the zero page the
  debugger's symbol over it when the cell has room for two lines, the I/O
  page each switch's short name (`ioName` without its explanation: "PAGE2
  on", "motor on"; no value — a read would flip the switch); there is
  nothing to navigate, so **no minimap** and no page axis. The pages read
  their bytes from the column that holds them, or, when it is hidden, from
  a **page source**: the same copy made for them alone under the same lock
  (`pageCols_`, values only for $0000-$01FF), frozen with the rest, its
  cells painted with the columns'. **Solo:** a click on a column's title
  text or a grid's caption shows it alone; the same click again brings back
  what was ticked before (tooltip on the title). A solo is not saved: the
  options text keeps the choice it will restore; new words `io=` `zp=`
  `stack=`, absent in an old string = on. **Jumps** (Go to, Back /
  Forward, the hottest bytes) to a byte whose column is hidden show that
  column, as before — unless a page grid shows the byte (the zero page
  alone, say): then it is selected there and the view centred on it.
* **The magnified grids** *(2026-11-29, owner's request)*. At the overview
  the I/O page, the zero page and the stack are one row of pixels each, and
  three quarters of the ROM column was an empty box. That box now holds them
  **16 × 16, a cell a byte**, in a hex dump's order ($x00 top left, `+0..F`
  across, `$00..$F0` down) — as **part of the map**, not an overlay.
  *The layout, one arrangement* (`heatview::layoutMagGrids`, redesigned the
  same day: the first one tried five arrangements with square cells and,
  depending on the window, picked one wider than the column or none):
  **stacked, I/O, zero page, stack**, each exactly the column's width — the
  `$x0` tick gutter (`ceil(0.72 em × 1.9) + 4`, 22 px at 13 px) inside it on
  the left, the cells ending on the column's right edge. Cell width =
  `floor((width − gutter) / 16)`; cell height = an equal share of the box's
  height once each grid's caption line (`ceil(1 em) + 3`), its `+0..F` row
  (`ceil(0.72 em) + 2`) and the gaps (`round(0.5 em)`, 7 px) are taken out,
  floored to whole pixels and **never taller than wide**. The floor is
  `max(4, floor(0.42 em))` — 5 px at 13 px, 8 px at 150 %. Short of height
  the top tick row goes first, then the stack, then the zero page; the "no
  ROM or I/O" note shows only when even the I/O grid cannot fit. So a
  330 × 510 box (1500 × 860 with the inspector) holds the three at 19 × 8
  px, the side column's ~126 × 460 the three at 6 × 6, the quarter-window
  layout's 185 × 150 the I/O page alone at 10 × 7. Pinned by
  `memory_heatmap` § 11 over a sweep (120-600 × 80-900, 100 % and 150 %):
  inside the box, flush right, in order, apart, a taller box never fewer.
  *In the map:* `layoutMagGridsOnMap` lays them out over the box as the
  **fit** transform draws it, in map units, again only when the fit changes
  (a resize, a column shown or hidden, the UI scale, $0000 at the bottom),
  never on a zoom; each frame `magGridToScreen` takes them through the
  view's transform like every byte — they **zoom, pan and clip** with the
  map (and the drawing is clipped to the box as a belt). Zoomed until a
  value fits (the map's own `valueFits` / `drawCellValue`), a zero page /
  stack cell shows its value; the I/O page shows none, as the map does not
  read `$C000-$C0FF`. A grid drawn smaller than the floor is skipped. The
  map ↔ screen mapping is pinned at the fit, zoomed ×4 on the I/O grid and
  panned half out. *Legible at a glance:* a caption per grid in the column
  titles' size and colour — "I/O  $C000-$C0FF", "Zero page  main", "Stack
  aux bank 3  SP=$E7"; the cells on the canvas colour with **hairline
  seams** from 6 px in that direction, in a 1 px frame; ticks always, every
  row or every other / fourth as the height allows, the hovered row and
  column lit. Each cell is `compose(liftForGrid(cell))` — the map's one
  colour function over a pre-scaled cell: a never-touched byte's background
  raised to `52 + bg / 2`, a neutral base clearly lighter than the canvas
  (no "black hole" grid), every access level raised to `96 + level × 0.625`
  (0 stays 0, the order of levels is kept, so Recent / Cumulative, the four
  filters and Freeze read exactly as on the map — pinned). The pointer, the
  selection and SP are outlined **outside** the cell, 1.5 px over a dark
  3 px halo, which stays visible on a 10 × 6 px cell. *Minimap:* each grid
  in its place in the inset, from its own 16 × 16 texture (`liftForGrid`,
  max-pooled with a 16-wide source below a pixel a cell); the view rectangle
  covers the grid zoomed on, a click or drag there moves the view. *What:*
  the zero page and the stack are the bank the CPU addresses now —
  `Memory::debugBank($0000)` under the lock refresh() already takes, as the
  rails ask it — and with ALTZP in aux, the bank the AUX column shows
  (RamWorks); with MAIN (or AUX) hidden that grid is not drawn. *How:* a
  cell is its byte — hover, click, shift-drag, double-click and right click
  do what they do on the map (status line, inspector, crosshair and outline
  on the byte's own cell, BP / BPMR / BPMW / Watch in the byte's bank), at
  any zoom. Go to, Back / Forward and the hottest bytes still land on the
  byte's own row. The tooltip names the **switch** (`AppleIoNames.h`, the
  Debugger's table; `$C0nX` named for the card in slot n — "Disk II slot 6:
  motor on" as the listing says it, else the card's name and register), the
  zero page's **symbol** (labelled bytes carry the map's blue corner tag),
  and on the stack **SP**, the first free byte `$0100 + SP` — read from the
  CPU under the same lock, kept while frozen, drawn only in the bank the CPU
  uses. The status line and the inspector name `$C0nX` the same way. The
  **PNG** includes the grids' cells, where they sit in map units.
* **Locating a byte.** Wheel zoom about the pointer (to 64 px a byte), drag
  to pan, Home / the expand button to fit. With **Fill** (default) a row
  fills the window's height at the fit. Address axes, the hovered page
  highlighted; a crosshair; the hex value in each cell from ~19 px; the
  **debugger's labels** from 12 px, drawn so no value is hidden — a blue
  marker in the byte's corner, the name in the cell's top margin when there
  is room above the value, the whole name on a flag only for the byte under
  the pointer or the selection (looked up for the visible bytes when the
  view moves, cached otherwise); once the values show, the **region names
  move to a wider left gutter** beside the page axis (a bar spans each
  region's rows, the name sticks to the top of the view) instead of lying
  over cells; a **loupe** in the tooltip below 16 px; a **minimap** while
  zoomed in — translucent, outlined, each column labelled, anything touched
  since Clear lifted so it reads at that size, the view as a bright
  rectangle; click or drag on it to move, its "-" folds it to a pill (and
  back); it jumps to the upper corner while the selection, a Go to's byte or
  the pointer of a drag would be under it.
* **The status line, always** (`_Status.cpp`): the byte under the pointer
  or the selection as a breadcrumb `MAIN › HGR1 › $2A13`, its bank as the
  debugger names it, label, value hex / decimal / ASCII; then its last
  access of each kind, and **where it shows on the screen**
  (`heatview::screenSpot` / `describeSpot`, the inverse of
  `Memory::textRowOffset` / `hiResLineOffset`, pinned over every row, line
  and column, the 64 / 512 screen holes included): text page, row and
  column, the 80-column column (AUX holds the even ones), the two lo-res
  rows; hi-res page, line 0-191, byte 0-39 and its dots, and the DHGR dots
  (AUX the first 7 of 14). The inspector shows the same.
* **Go to** an address, `bank:$addr` or a label (Ctrl+G; Ctrl or Cmd on macOS),
  or a click in the hottest list: the bank is shown, the view **zooms until
  the value is readable**, centres, selects and rings the byte. Back /
  Forward (Alt+Left / Alt+Right, or the arrows) walk the jumps.
* **Inspecting and acting**, as before: click selects; arrows / Page Up-Down
  move it; the inspector has the CPU address and bank, where bank 1 really
  sits, region, screen spot, label, soft-switch name or slot, value, and per
  kind how long ago, how often and by which instruction (a button to the
  listing; the action buttons wrap to the panel's width). Shift-drag
  selects a range: its summary and **Break on write / read** over it in the
  bank each byte answers in. Right click: BP / BPMR /
  BPMW / read-or-write by bank, Watch, the listing (also double-click /
  Enter), the Memory viewer, zoom, copy. Keys (window focused): arrows, Page
  Up/Down, Esc, Enter, Ctrl+G, Alt+Left/Right, Home, + / -, **F** freeze,
  **C** clear — listed in *Legend and controls*.
* **PNG** of the map with its rails (2 px a byte, `screenshots/`).

**Cost of the open window.** `heatmap_ui_probe` times a frame of the real
window (GL included) at 1500 × 860, three columns: **3.0-3.9 ms at the fit,
3.1-3.8 ms zoomed in**, of which the copy under the lock + the paint is
2.8-3.5 ms — measured 2026-11-28 on the M1 with a load average of 5-13 from
other builds running (the earlier, unpooled window measured 1.3 ms at
1180 × 720 on a quiet machine). Per 64 KB plane (a scratch timing of the
GL-free functions, same conditions): `heatCells` 0.22 ms, `compose` 0.35 ms,
`smoothBackground` 0.11 ms, `maxPool` to 230 × 256 0.54 ms, the glow's
64 × 64 pool 0.13 ms; the ROM column is a quarter of a plane. What keeps it
there: the fade is a table over the horizon, kept while the style holds;
`compose` is integer tables; the glow pools heat only; a column scrolled out
of the view keeps its texture.

**The probe** loads the app's fonts (`UiFonts.cpp`, moved out of `main.cpp`
so both share it — its PNGs used to show "? Clear") and theme, runs a //e
program that clears HGR1 and loops between French Touch's markers, and
drives the window with its own mouse and keys: the overview's three grids
(a hover on `$C066` reported as the hovered byte, a click on `$0010`
selecting MAIN's, the wheel on the I/O grid — its cells grown and still
their bytes — and a click on the minimap over the zero page grid, whose
cells then show their values; the overview again at 490 × 800, 700 × 400
and 380 × 700, asserting how many grids show, that none passes the column's
edge, that every toolbar control is inside the window and the map starts
under the toolbar, and at 380 wide that the View popup opens whole; the
zero page alone at 1500 × 860 and 490 × 800 — one grid, most of the
canvas, cells large enough for values, the hovered cell $0010; a solo on the
Stack caption and back; ROM & I/O hidden giving a pages column), hover,
wheel, click,
shift-drag, right click, Home, Go to a label, a drag on the minimap, its
collapse and back, Alt+Left, the View popup (whole and on screen) —
checking each result and saving a PNG of each step, the FT palette last.
Its machine holds real contents, not only the `00 FF` power-on fill: the
//e ROM when `roms/apple2e.rom` is there, a text page 2, a picture on HGR2,
a pseudo-random code-like block at $6000 and a zeroed buffer.

Not done: the map across the rewind history (a rewind clears it).

Pinned by `memory_heatmap` (the acceptance case — a program clearing HGR
page 1 lights exactly `$2000-$3FFF`, in MAIN, and in AUX under RAMWRT; the
two $D000 banks, ALTZP, ROM, I/O and a RamWorks bank each in their plane;
debugger pokes left out, DMA apart, counts, interrupt load; an instruction
stopped at a breakpoint and resumed, and one an IRQ pre-empted, executed
once each, on the real debugged loop; Clear releasing a RamWorks plane and
Freeze copying only the planes drawn; locate / cpuAddress inverses; detach,
time jump, Freeze, the watchpoints; FT's
colours bit for bit, background, fade and trail, POM2's palette, the glow;
the fade table; the shown pages; regions; hit test, zoom; the options'
round-trip, old strings included; a 6502 program timing itself between
$C067 / $C066 and $C069 / $C068 to the cycle, a read of $C066 ignored,
min / max / mean, an IRQ inside a section, a stop with no start, FT's bars
and scales; max-pooling at every width 1-256, per kind, the background
filtered; the screen spot of every text and hi-res byte). `heatmap_ui_probe`
(`make probes`) as above. `pom2_bench --heatmap` attaches the recording with
a minimal hook.

### Video capture (`pom2_corpus --video`, UI-021)

`Core::lastVideoFrameStart()` (= `Memory::videoPublishedFrameStart()`)
changes once per finished frame; `pom2_corpus` polls it after each
4096-cycle `run()` slice (shorter than a frame, so no frame is skipped or
doubled) and renders that frame with `renderFrame()` — the frame the beam
finished, in emulated time. Each frame: `DIR/<title>/NNNNN.png` and a line
`index hash` in `frames.txt`, the same 64-bit hash as a corpus check. At
each `check` step the check's hash must equal the last frame recorded, or
the title fails. With `ffmpeg` on the PATH, `DIR/<title>.mp4` at the exact
rate (`cpuClockHz/cyclesPerFrame`), scaled nearest-neighbour to 560x384 so
280- and 560-wide frames share one size. Pinned by `corpus_video`.

### Instruction trace and callgrind export (`InstructionTrace`, `ProfileExport`)

UI-017. The Debugger knows only `InstructionTraceSink` (header-only): every
binary that compiles `Debugger.cpp` keeps its link line. `beginStep` — the
one place both the run loop's `onInstruction` and F7's explicit step pass —
calls `before(pc, bank)`, which reads the bytes through `peekCpuView` and
the registers going IN; `onStepCompleted` calls `after(cycles)`, which
writes the line; an interrupt taken instead writes `---- interrupt ->
$XXXX`. A breakpoint-stopped instruction is announced and never written.
Tokens: `%PC %BANK %BYTES %DIS %A %X %Y %P %SP %FLAGS %CYC %TOTAL %LABEL %%`
(`%BYTES` 8 wide, `%DIS` 16 wide, longest token matched first). An attached
trace arms the debugger like profiling (the debugged loop, ~50 bytes per
instruction on disk).

`callgrindProfile` ([B] Valgrind callgrind format): `positions: instr`,
`events: Cycles Visits`, `ob=`/`fl=` the physical bank, `fn=` the nearest
label at or below the address among its bank's and the bank-free labels
(`DebuggerSymbols::labels`, so a cc65 `.dbg` names C functions), else
`page $XX`. Flat costs only. Pinned by `instruction_trace` and
`headless_trace_profile`.

### OS-call trace (`OsCallTrace.h/.cpp`)

Every ProDOS MLI call the 6502 makes and every CP/M BDOS call a card Z80
makes, decoded and paired with its result — the tool that would have
decoded the ALS card and the Premium SoftCard from their own software.
Idea and call tables after izapple2's `traceProDOS.go` / `traceCpm.go`.

```
MLI  $08F3 OPEN "QUIT.SYSTEM" buf=$1400 -> ref=1
MLI  $0800 GET_FILE_INFO "atinit" -> ERR $46 file not found
BDOS $94C3 F_SFIRST ????????.??? -> A=$00
```

- **Pairing.** A call is caught at its entry (`$BF00`, Z80 `$0005`) and
  closed when the CPU reaches the return address *at the stack depth the
  call returns with* (MLI: JSR + 6, SP + 2; BDOS: the pushed word, SP + 2).
  A nested call, an interrupt or an inline-argument routine therefore
  cannot close it early. A call the stack passes beneath without returning
  is printed `(no return)`; MLI QUIT and BDOS 0 are printed at entry.
  Reaching the return address at the right depth *is* a return, whatever
  got the CPU there.
- **MLI half** rides the Debugger hook: `Debugger::armed()` includes it, so
  it puts the CPU on the debugged loop only while it is on.
- **One offer per instruction, for every 6502 decoder** *(2026-11-07)*.
  `OsCallTrace::offer6502` drops an offer at the same (pc, SP) as one not yet
  retired (`retire6502`, from `onStepCompleted`) — a stop then Run, or an
  explicit step after a breakpoint — and an interrupt entry stacks the
  pending offer so the same (pc, SP) after the RTI is dropped once
  (`interrupted6502`). Before it, COUT printed `OOKK` for `OK` under a
  breakpoint at `$FDED`. Explicit steps offer too (`beginStep`).
- **BDOS half** is a `pom2::Z80Observer`. The Z80 core calls it before each
  instruction (not for an interrupt entry, a HALT cycle or the opcode behind
  a DD/FD prefix) — one pointer test per `step()` when unset.
  `SlotBus::setZ80Observer` hangs it on every card's `z80Core()`, and on any
  card plugged later; it reads through `Z80Bus::z80Peek`, which the SoftCard
  (6502 space), the ALS card (its Apple window) and the SoftCard II (its
  boot-mode latch) override so a trace never takes a byte or stamps an
  access. The SoftCard II replays a stalled instruction; a second entry at
  the same depth with the same return address is ignored.
- **SmartPort** (`SP`). Entry = a 6502 instruction at `$Cn00 + $CnFF + 3`
  of a page whose ID bytes say SmartPort (`$Cn01/03/05/07` = `$20/00/03/00`),
  read in the CPU's view — so INTCXROM and the //c's own `$C500` count as
  they do for the fetch, and the ProDOS entry at `$CnFF` is not a call. Same
  inline shape as the MLI (`JSR` / cmd / list), with a 4-byte list pointer
  when the command has bit 6 (the extended set, printed `.X`). Result: A /
  C, X/Y the byte count; a bus STATUS (unit 0) shows the device count, a DIB
  (code 3) the name and size. The check runs only for PCs in `$C100-$C7FF`.
- **Apple Pascal BIOS** (`PASC`). The system keeps the BIOS table's address
  at `$EC/$ED`; a PC on an entry (offset a multiple of 3, up to 60) is logged
  with its arguments — A for the character and unit, the stack for CINIT and
  the block calls. Entries only: the BIOS goes back through the p-machine.
  CREAD/CWRITE are left out (every keystroke and character), as izapple2's
  `tracePascal.go` does, whose table this is. The table must look like one:
  its first three entries the same `JMP` or `JSR` — Pascal 1.1's sits at
  `$FF00` in the language card and is `JSR $FF9E` ×n, dispatching on the
  return address. Without that test the power-on pattern (`$EC/$ED` =
  `$FF00`, the Monitor ROM) logged a phantom PSUBDRV. On the 1.1 boot disk
  the trace shows `DINIT drive=4`, then `DREAD … block=2 len=2048` — the
  directory, blocks 2-5 — which confirms izapple2's block / length / buffer
  layout; the unit (A) and drive words it marks as unsure read 0 there.
- **Monitor** (`MON`). COUT (`$FDED`, while it holds `JMP (CSW)`) collected
  into one line per CR, and each GETLN (`$FD6A` / `$FD67` / `$FD6F`, `LDA $33`
  checked) paired with its line (`$0200`, X long). Integer BASIC prints its own
  prompt and enters the key loop directly (`$E3CE`: `TYA` / `TAX` / `JSR $FD75`),
  so a `$FD75` with no call open at that stack depth is logged as `NXTCHAR`, its
  prompt taken from COUT. GETLN's own output — its
  prompt, the key echo — is not program output and is kept out. DOS 3.3 runs
  a command at the echo of its CR and hands back an empty line, the buffer
  cleared: the echo then says what it took (`-> "" (DOS took "CATALOG")`).
  A GETLN the stack unwinds past is closed `(not returned)` — while one is
  open the step watches SP, since an open call that never closes would hide
  every later line. DOS's own CATALOG printing bypasses `$FDED` and is not
  seen. After izapple2's `traceMonitor.go`.
- **Disk II head** (`DISK`), the first card to speak through `CardTraceSink`
  (a pointer on `SlotPeripheral`, hung by `SlotBus::setCardTrace`; unset, one
  test per `$C0nX` access). `DiskIICard::handleSwitchAccess` compares the
  state an access found with the one it left: consecutive steps one way are
  one `seek a -> b` line, closed by the data latch, a turn, a drive change;
  the head held against track 0 while the phases sweep (the boot PROM's and
  RWTS's recalibration) is one `recalibrate` line with its bounce count;
  `motor on` when the spindle starts, `motor stopped` when the 556 runs out
  (DiskIICard_Cycles.cpp) — RWTS commands the motor off after every sector
  and the drive turns through the next one, so the commands are noise.
- **Applecorn** (`MOS`, `OsCallTrace_Guest.cpp`). While RAMRD is on, the
  entry into the MOS kernel ($D000+) from below $C000 is a call, named through
  the page-2 vectors and the `$FFxx` block; the way back out is its result.
  Language (`$8000`) and service (`$8003`) entries too. Console calls are left
  out. Checked on Applecorn 0.54: `OSWORD 0 … "PRINT 6*7"`, `OSCLI "*CAT"`
  with ProDOS's directory read under it (MLI on at the same time).
- **CP/M-65** (`CPM65`). izapple2 hard-codes the entries of one build; they
  move with every build, so POM2 recognises them by their code at the PC:
  the BDOS ENTRY prologue (`STA/STX param, JSR, JSR icall, JMP`, icall's
  `LDA,Y PHA LDA,Y PHA RTS` checked through the JSR) and the BIOS's
  `jmpdispatch` over a 16-entry table that follows it (a driver's strategy
  routine dispatches the same way over a table elsewhere). BDOS calls pair
  with their return (A, X, C; READ_LINE shows the line); BIOS SETSEC / SETDMA
  fold into the READ / WRITE line. Console calls are left out. Checked on the
  CP/M-65 //e disk: `READ_LINE -> "DIR"`, `FIND_FIRST` / `FIND_NEXT`.
- **Switches.** `EmulationController::setOsCallTrace(pom2::OsTraceKinds)`
  (under the lock); the Debugger panel's "OS calls and traces" section (copy
  to the clipboard); `pom2_headless --trace-mli/-bdos/-sp/-pascal/-monitor/
  -disk` print to stderr (a ][ / ][+, or a //e with `--iie`); `os_trace_probe` (`probes`
  target) boots a //e enhanced on a 5.25" or 3.5" disk with any of them.
  4000 lines are kept. A time jump drops the open calls. Any 6502 trace arms
  the Debugger hook (`OsCallTrace::any6502`). The field is `pascalBios`, not
  `pascal`: that is a macro on Windows.

Pinned by `os_call_trace` (stub MLI, BDOS, SmartPort dispatch, Pascal table,
Disk II head, Monitor, Applecorn and CP/M-65 shapes, no-return cases,
observer propagation). Checked by hand on ProDOS 2.4.3, DOS 3.3, SoftCard
CP/M 2.2, Apple Pascal 1.1, Applecorn 0.54 and CP/M-65.

### Thread exception barrier (`ThreadGuard.h`)

An exception that escapes the callable of a `std::thread` propagates nowhere:
it calls `std::terminate()`, which kills the process with **no log line, no
message and no snapshot**. To the user that is indistinguishable from a
segfault, and to you it is a bug report with nothing in it.

POM2 spawns a dozen long-lived threads, each named by its guard tag (the
string `guardedThread` / `runGuarded` logs a crash under; line numbers as of
2026-11-13) — the CPU worker (`"Emulation"`, `EmulationController.cpp:763`),
the 3.5" write-back queue (`"Disk35WriteBack"`, `EmulationController.cpp:563`),
the media-commit worker behind the block and floppy autosave
(`"MediaCommit"`, `BlockWriteBackExecutor.cpp:135`), the SSC telnet worker
(`"SSC"`, `SuperSerialTcpTransport.cpp:107`), the FujiNet SP link
(`"FujiNet"`, `SpOverSlipLink.cpp:149`), the FujiNet HTTP fetch worker
(`FujiNetNetDevice.cpp:424`), the print-history writer (`"PrinterHistory"`,
`PrinterHistory.cpp:495`), the AI control server (`"AI"`,
`AiControlServer.cpp:408`), the LaserWriter/Ghostscript spooler
(`"LaserWriter"`, `PostScriptRender.cpp:560`), the RetroBIOS ROM fetch
(`"RomFetch"`, `RomStatus_ImGui.cpp:123`), the two detached DNS lookups
(`W5100NameResolver.cpp:164`, `SocketUtil.h:189`), the CLI deferred-action /
autoboot threads (`"CLI"`, `main.cpp:1042`, `:1091`) and the `ChildProcess`
reapers (`ChildProcess.cpp:512`, `:943`, guard hand-written — see the comment
at `:504`). An audit on
2026-08-22 found the rule written down at exactly one of them, in `main.cpp`'s
CLI deferred-action thread, and applied at two. The most exposed was the one
with no guard at all: `workerLoop()` calls `rewind_.capture()`, which grows
multi-MB vectors against a 256 MiB budget, so `bad_alloc` there is a live
possibility rather than a theoretical one.

`ThreadGuard.h` is that rule factored out. Spawn through
`pom2::guardedThread(tag, fn)`, or wrap an existing body in
`pom2::runGuarded(tag, fn)` when the thread is constructed some other way (the
two detached lookups need this: both have a promise or a refcount to settle on
the failure path, which the guard cannot do for them).

What it does **not** do: restart the thread, or repair state the dying thread
was halfway through mutating. It converts an unobservable process death into a
logged, observable dead thread. A caller with a coherent "this subsystem is
stopped" state to publish should do so right after the guard returns — the CPU
worker sets `Mode::Stopped` and `workerParked_`, so `waitUntilParked()` returns
at once instead of burning its 200-step poll on a thread that will never park.

Pinned by `thread_guard`. That test cannot assert the usual way — a regression
kills the process rather than failing an assertion — so the throwing cases run
in a **forked child** whose exit status the parent checks. Verified falsifiable:
with the barrier removed from a copy of the header, the test exits 1 and
reports `child died on signal 6`.

## Package payload — `packaging/bundle.manifest`

**ROMs (2026-10-29).** A desktop package carries **no** firmware: `roms/`
holds only `floppy_samples/`, `printer_samples/` and the README, and
`stage_data.sh --verify` fails any other file there. The //c and //e ROMs
(`apple2c-32Kv0.rom`, `apple2e.rom`, `apple2e_char.rom`,
`mouse_341-0270-c.bin`) are `wasm` entries, for the browser alone. Dumps come
from `tools/fetch_test_media.py` in a checkout and from
`MainWindow_RomOffer.cpp`'s first-launch offer in a package. `MainWindow`'s
constructor probes //e → ][+ → //c and falls back to the //c PAL when only
the //c firmware resolves (the browser bundle). The release boot smoke passes
`--rom` from the checkout, since the package has no ROM to boot.

**One list, four consumers.** What ships inside a package used to be spelled
out by hand in four places — `CMakeLists.txt`'s `install()` rules,
`package_macos_release.sh`, `package_windows_release.bat` and the WASM
`--preload-file` block — and they had already drifted: the browser bundle
carried `floppyemu/` and the whole `fonts/` + `pic/` folders (4 MB of
photography nothing reads), the desktop packages carried neither.

`packaging/bundle.manifest` is now the single source. Format is
`<kind> <source> [<destination>]`:

| kind | meaning |
|---|---|
| `dir`  | copy the whole tree (`roms/floppy_samples`, `fonts`) |
| `file` | copy one file, optionally renaming (`packaging/roms_README.txt roms/README.txt`) |
| `wasm` | browser build ONLY — never in a desktop package |
| `deny` | must NEVER appear in any package; the guard asserts it |
| `denyglob` | same, by file-name pattern, *inside* a copied `dir` |

`denyglob` exists because a `dir` entry copies the **working tree**, not what
git tracks: two ROM `.zip` archives sitting in `roms/` shipped in a
locally-built WASM bundle, where nothing would have noticed them (CI builds
from a clean checkout, so its bundle differed from the committed one). Those
two archives **are** git-tracked — the comment that called them untracked was
wrong, and was corrected on 2026-09-07. They have since left git with the
rest of the firmware (2026-10-29: `roms/` tracks only the floppy and printer
samples); the manifest keeps any archive out of packages either way.

**`deny` is enforced by all three parsers, not only the verifier**
*(2026-09-07)*. It used to be checked by `--verify` alone — at `-maxdepth 4`,
case-sensitively, files only — so a denied folder nested deeper inside an
allowed `dir` walked straight through `install(DIRECTORY roms/)` and
`stage()`, and the WASM preload appended `disks_3.5` the manifest denies. Both
lists are now applied by the `install()` rules, by the emcc preload and by
`stage()`, matched **case-insensitively against directories as well as files,
at any depth** (`foo.ZIP/` used to be invisible twice over: wrong case, and a
directory). CMake gets there by translating each glob into a case-insensitive
REGEX — `install(DIRECTORY)`'s `PATTERN` is a case-sensitive *name* glob and
does not apply to directories, so `pom2_glob_to_ci_regex` builds a `[aA]`
class per letter (`CMakeLists.txt`). `--verify` also now **fails a payload
directory that holds only notes** (README/LICENSE-class files): that is an
empty payload, and the old non-empty check passed it — and, since
2026-10-29, any file in `roms/` beyond the samples and the README (no
firmware in a desktop package). Six new negative controls in
`--self-test` cover the cases.

Consumers:

- **CMake** parses it near the top of `CMakeLists.txt` into
  `POM2_BUNDLE_DIRS` / `POM2_BUNDLE_FILES` / `POM2_BUNDLE_WASM`, then derives
  *both* the `install()` rules (so the AppImage, staged with
  `cmake --install`, and the `.deb` inherit it) and the WASM
  `--preload-file` list. Two parsing gotchas are load-bearing and commented at
  the call site: `file(STRINGS)` needs **`ENCODING UTF-8`** (it otherwise
  treats a multi-byte character as binary and *splits the line*, handing back
  the tail of a prose comment as an entry), and the comment is stripped with
  `FIND`/`SUBSTRING` rather than a regex (CMake's `.` does not match the bytes
  of a multi-byte character, so `#.*$` stops at the first em-dash).
- **`packaging/stage_data.sh <dest>`** stages the same list for the packagers
  that do not go through `cmake --install` — the macOS `.app`, the Windows
  `.zip` (which calls it through Git Bash).
- **`packaging/stage_data.sh --verify <dest>`** is the guard the six release
  packaging jobs run against their staged trees. Both failure modes it catches are silent: a missing font drops
  the UI to ImGui's bitmap face with blank icon boxes, and a leaked
  `disks_5.4/` turns a 6 MB download into a 200 MB one carrying media that is
  not ours to redistribute.

Pinned by **`bundle_manifest`** (`--self-test`): stage into a temp dir, verify,
then plant a deny-listed folder and require the verifier to *reject* it — a
guard that always passes is worse than none, because it reads as a guarantee.

**`bundle_manifest_install`** *(2026-09-16)* runs the other two parsers for
real (`packaging/check_package_payload.sh <build>`). The configure dumps what
it parsed to `<build>/bundle_manifest.parsed` — the five kinds, the emcc
exclude patterns (`POM2_WASM_EXCLUDES`, now computed outside the EMSCRIPTEN
block for exactly this) and `POM2_DATADIR` — and the script compares the
kinds with `stage_data.sh --list parsed`. Then it plants a control file and
three leaks under `roms/` (`.pom2-paytest-*`: a differently-cased archive,
an archive-named folder, a denied folder nested inside), runs
`cmake --install` into a temp prefix and `--verify`s it, and runs the
patterns through Emscripten's `tools/file_packager.py` `add()` — imported via
`em-config EMSCRIPTEN_ROOT`, or a copy of emsdk 6.0.8's walk when there is no
Emscripten (the CI Linux runner) — with a no-pattern negative control. It
shares `RESOURCE_LOCK source_payload` with `bundle_manifest`, which plants
too. Found by its mutation run: emsdk 6.0.8 tests directories against the
patterns as well, so the directory form below is redundant there.

**Browser and desktop disks.** The manifest retains `wasm floppyemu` as a
browser-only media folder, but it is no longer the default boot source.
`wasm/shell.html` selects `iic-pal` and `bundled_disks/DIX-fix.po` unless URL
parameters override them. The four explicit `bundled_disks/` file entries
ship on desktop and in the browser; personal media libraries remain excluded.
The former `floppyemu/DIX.po` default replaced the deleted Total Replay image
in 2026-09; that history does not describe the current default.

**Boot smoke.** `pom2_headless --frames 300 --screenshot out.ppm` runs N frames
inline through `tickFrame()` (no worker thread, no sleeps, deterministic),
renders one `Apple2Display` frame and fails with exit 3 if every pixel matches
the top-left one. It resolves ROMs through `pom2::findResource`, so running it
from a package's `usr/` exercises the package's *own* asset resolution —
which is why every release job runs it against the packaged binary, and why
`POM2 --help` (which passes just as happily with an empty `roms/`) is not
enough. Pinned locally by `headless_boot_capture`. With no disk it also skips
plugging the Disk II: an empty drive parks the II+ autostart in the boot PROM
forever and photographs the uninitialised text page.

For this frontend, a positive `--frames N` or any `--screenshot path` enables
capture. A screenshot with no positive frame count runs 300 frames;
`--frames 0` alone retains interactive mode. The P6 PPM file is written
before the flat-colour check, so an exit-3 capture can still be inspected.
That check establishes only a nonuniform image, not a successful guest OS
boot. Capture skips the SSC TCP listener and setup paste. Interactive mode
requires a disk (with no `disk2.rom` the card boots POM2's own PROM), starts the SSC listener on port
6502 by default and queues `PR#2\rIN#2\r` after six emulated seconds; use
`--port`, `--paste-after`, `--setup` or `--no-setup` to change those defaults.
The legacy disk probe is `disks_5.4/dos33_master.dsk`; packages require an
explicit `--disk` to select a curated image. `--rom` changes the firmware
file without applying a desktop profile or enabling IIe memory mode (`--iie`
does the latter; the CPU follows the dump — NMOS on a ][, a ][+ and an
unenhanced //e).

**The browser demo deploys from CI, not from the branch** (2026-08-23).
`ci.yml`'s `wasm` job stages the bundle it just built under `_site/wasm/`
and the `pages` job ships it with `actions/deploy-pages` on every push to
`main`, so the demo at `habib256.github.io/pom2/wasm/` is always the commit
it claims to be. Before that, Pages served a committed `wasm/` copy and
`tools/wasm_stamp.sh` fingerprinted the sources to catch it going stale — which
turned every push touching `src/` red until someone re-committed 38 MB of
binaries (`POM2.wasm`: 39 commits, packfile 383 MiB). Both the guard and the
committed copy are gone; tracked `wasm/` sources are `shell.html`,
`browser_files.js` (the file-selector/download bridge) and `serve.py`.
The staged outputs are `.gitignore`d.

**Four things the packaging audit found** *(2026-09-09, bug hunt #16)*.
(1) The SDK install rules (`libpom2_core.a`, `include/pom2/`, the CMake
package) carry `EXCLUDE_FROM_ALL`, because a `COMPONENT` does not keep files
out of a plain `cmake --install`, which every packager runs;
`sdk_component_excluded` reads the generated `cmake_install.cmake` back. (2)
The WASM link emits the directory form (`<glob>/*`) of each `denyglob` as
well as the file form, since emcc's `--exclude-file` is fnmatch on file
paths (the 2026-09-16 walk through emsdk 6.0.8 shows its packager prunes a
matching directory with the file form alone), and
`bundle_manifest --self-test` asserts both spellings are present. (3)
`tools/check_workflow_pins.sh` passed a tree with four unpinned
dependencies: its image regex was anchored at line start, so an image
that is a key's *value* (`image:`, `BUILDER_IMAGE:` — the shape
`release.yml` actually uses) was never inspected, it globbed `*.yml` only,
and a composite `action.yml`'s own `uses:` lines were never scanned. It
scans every workflow and action in both spellings now and matches images
anywhere on a line. (4) `stage_data.sh --self-test` planted two files in
the source tree's `roms/` before arming its cleanup, so a failing or
interrupted self-test left debris in the repository. And in
`tests/CMakeLists.txt` the two directory-wide sweeps (SKIP_RETURN_CODE 77,
`POM2_MEDIA_WRITE_DEFAULT=protected`, the TIMEOUT floor) sat above the
last sixteen `add_test` calls appended since 2026-09-07, which therefore
ran with media writable and their own timeouts; the sweeps are the last
thing in the file under a banner, and `test_property_sweep` reads the
generated `CTestTestfile.cmake` back so the next append cannot miss them.
Noted then, all three fixed since (ARCH-005, 2026-10-24): `POM2_CORE_SOURCES`
listed three files twice; `coverage.sh --update` lowered the floor
unconditionally (it now needs `--lower`); `check_file_sizes.sh` never saw
`.hpp`/`.cc`/`.inl` or anything outside `src/` and `tests/` (it now scans
`include/` and `examples/` too, every first-party extension).

## WebAssembly (browser build)

Driver: `build_wasm.sh` → `wasm/{index.html, POM2.js, POM2.wasm,
POM2.data}` (untracked; the shell template is `wasm/shell.html`, the dev
server `wasm/serve.py`). User-facing summary lives in `README.md`
[Technical overview](README.md#technical-overview) and the
[user guide](docs/USER-GUIDE.md).

**Single-threaded by design**. No `std::thread`, no `SharedArrayBuffer`,
no COOP/COEP — runs on any static host (GitHub Pages, Cloudflare
Pages, plain S3). The CPU worker thread is replaced by
`EmulationController::tickFrame()` called from the render loop in
`main.cpp` (look for `#ifdef __EMSCRIPTEN__`). Trade-off vs the
native build: no POM2 CPU worker thread. Audio is delivered through
miniaudio's Web Audio backend — a ScriptProcessorNode, so the callback runs
on the main thread between frames; hence a 2048-frame starting period there
(4096 on mobile, 256 on the desktop — `AudioBufferPolicy.h`, a ladder climbed
on late callbacks), and jitter buffers (Mockingboard / Phasor `targetLag`) that
add the callback's own span. See CHANGELOG 2026-10-23.

**The canvas is the whole page.** `wasm/shell.html` sizes it to the
viewport (`100vw` × `100vh`), and `main.cpp` sets the GLFW window to the
canvas's CSS size at start-up and on every page resize
(`emscripten_set_resize_callback`), so ImGui's main viewport — and the
DockSpace over it — is the browser window. It used to stay 1125×825 with
the page letterboxing it, and a wide window gave the panels nothing. The
backing store is in CSS pixels (no `GLFW_SCALE_TO_MONITOR`), as before.

**CMake Emscripten branch** (`if(EMSCRIPTEN)`):

- `-sUSE_GLFW=3 -sUSE_WEBGL2=1 -sFULL_ES3=1` — Emscripten ships
  GLFW3 + WebGL2 ports built-in, so the ImGui GLFW/OpenGL3 backends
  link unchanged.
- `-sINITIAL_MEMORY=134217728` (128 MiB) `-sALLOW_MEMORY_GROWTH=1` —
  grows on demand; 128 MiB is enough for a IIe with RamWorks III
  + a few mounted HDV images.
- `-lidbfs.js` + `-sFORCE_FILESYSTEM=1` — IndexedDB-backed filesystem
  mounted at `/persistent` by the shell preRun hook
  (`wasm/shell.html`), and **that is where `state.cfg` and `imgui.ini`
  go** since 2026-09-01 (`pom2::userConfigDir()`). See
  [§ Browser persistence](#browser-persistence-idbfs) for the three
  parts, none of which is optional.
- `--preload-file roms@/roms …` — the payload `packaging/bundle.manifest`
  lists (the `wasm` ROMs — //c, //e, //e character, mouse — and the
  floppy/printer samples, `fonts`, the whole `pic/` folder,
  curated `bundled_disks/` files, plus browser-only `wasm floppyemu`),
  baked into `POM2.data` at build time
  (the old `POM2_WASM_BUNDLE` list was never read and is gone). The 3.5" library is opt-in via
  `-DPOM2_WASM_BUNDLE_DISKS=ON` (appends `disks_3.5`; `disks_5.4` +
  `hdv` are excluded — too large).
- `pom2_headless` target is skipped under EMSCRIPTEN
  (the `if(NOT EMSCRIPTEN)` around `add_executable(pom2_headless`, `CMakeLists.txt`) — no TCP listener,
  no terminal.

**Compile-out gates** (host-socket bridges, guarded by
`#if POM2_HAS_SOCKETS` — defined in `Pom2Build.h`; 0 only under
Emscripten now that Windows is a full host-socket target):

| Subsystem | Stub behaviour | Apple II side |
|---|---|---|
| Super Serial Card TCP listener (`SuperSerialTcpTransport.cpp:54`, `:117`, `:150-236`) | the TCP transport's `start` (`SuperSerialTransport.h:43-50` — `start`/`stop`/`isListening`/`port`) returns false + logs and `stop` only clears the flag, so `startListening` (`SuperSerialCard.h:220`) returns false | ACIA still emulated — software inside the Apple II can still PR#2 / read $C0A9; just no host network bridge |
| AiControlServer HTTP listener (`AiControlServer.cpp:359+`) | `start()` returns false; `stop()` no-op | None — entire feature is a host-side control plane |

### Per-drive link parameters (`wasm/setup_link.js`, `--mount`)

WASM-004. `?sNdM=` (Apple2TS's keys, slot 1-7, drive 1-14) per drive, a
URL or a bundled path; `?boot=sNdM` picks the boot disk, else drive 1 of
the highest slot (the Autostart scan). `?url=`/`?disk=`/`?nodisk=` keep
their meaning and take the boot. The planner is a `--pre-js`, so shell.html
plans and downloads in a `preRun` (one folder per drive under
`/uploads/url/`); the boot disk becomes the positional and every other
drive `--mount sNdM:<path>`, which `main.cpp` applies after the boot and
the blank disk through `MainWindow::mountIntoDrive`: the drive rack's
`mountEmptyDrive` for an empty drive, the storage layer's replacing mount
(`mountDiskII` / `mountMediaBay`, which flushes a dirty occupant) for one the
startup restore already filled — refusing it made a link silently lose that
drive. Both with a **read-only scratch `Settings`**, so the mount itself
writes nothing; like every mounted disk (the positional included), the
drive is still remembered at quit by `persistRebuildSettings`. Only a
drive-1 key can boot (the positional lands in drive 1); a value that is
neither an http(s) URL nor a bundle path is refused; a page with drive keys
or `?embed=1` skips the automatic browser resume (`skipBrowserResume`).
File ▸ Copy link to this setup hands the profile key and every mounted
drive to `Module.pom2CopySetupLink`, which maps MEMFS paths back
(`pom2UrlByPath` for downloads, the bundle path for bundled disks), writes
the clipboard and `history.replaceState`, and counts what an imported disk
kept out. Pure parts pinned under node by `wasm_setup_link`.

### Embed mode (`?embed=1`, WASM-005)

`?embed=1` adds `--kiosk`; under Emscripten `main.cpp` skips the kiosk's
monitor branch (a fullscreen request needs a user gesture), so kiosk is the
chrome-free render in the page canvas, settings read-only. shell.html posts
`{source: 'pom2', event, detail}` to `window.parent` with target `'*'` (no
visitor data in them): `boot` from `pom2FirstFrameReady` (`{preset}`),
`pause`/`running` from a 250 ms poll of `pom2_browser_running`, `error` from
every error path (abort, unhandled rejection, lost WebGL, a drive that could
not load). Nothing is posted without `embed=1` or when the page is the top
window. `tools/wasm_links_smoke.mjs` checks `boot` and the silence of a
plain frame; `pause`/`running` are not tested.

### Browser persistence (IDBFS)

Three parts, and the build is broken in a different way if any one of them is
missing. Landed 2026-09-01; the reasoning is in `CHANGELOG.md`.

1. **Where** — `pom2::userConfigDir()` (`ResourcePaths.cpp`) returns
   `/persistent` under `__EMSCRIPTEN__` and the platform config dir
   elsewhere. `Settings::resolveStorePath()` and main.cpp's `imgui.ini`
   both go through it; they used to be two copies of the platform dance,
   and the copies had already drifted under Emscripten.
2. **When it becomes durable** — `PersistentFs.h`. A write to IDBFS lands
   in the mount's memory image and reaches IndexedDB only on
   `FS.syncfs(false, …)`. Writers call `markPersistentStateDirty()`; the
   frame loop calls `pumpPersistentState()`, which debounces to one flush
   per 2 s and never overlaps two. `flushPersistentStateNow()` skips the
   debounce for the page's `visibilitychange`/`pagehide`.
3. **Who calls the writer** — nobody, without
   `MainWindow::persistSession()` (`MainWindow_Session.cpp`). The browser
   never destroys its MainWindow:
   `emscripten_set_main_loop_arg(..., simulate_infinite_loop=1)` unwinds
   `main()` without running the destructors of its locals, by design. The
   desktop calls `persistSession()` from `~MainWindow()`; the browser calls
   it on a 10 s heartbeat and from `pom2_persist_now()` (exported
   `EMSCRIPTEN_KEEPALIVE`, wired to the page's lifecycle events). The
   heartbeat is affordable because `Settings::save()` skips a save whose
   content matches the last one it wrote.

**The startup ordering, and why it carries a watchdog.** `FS.syncfs(true, …)`
is asynchronous, so the shell holds `run()` back with `addRunDependency` until
the populate finishes — otherwise `Settings::load()` can read an empty mount.
The failure mode of that fix is worse than the bug: a callback that never
fires means the dependency is never released and **the emulator never starts**
(splash up, no frame). A 5 s watchdog releases it regardless. Seen for real
during testing, not theorised.

**Testing it.** Two traps, both cost time:

- Headless Chrome reports the page as `hidden`, so `requestAnimationFrame`
  never fires and POM2's frame loop — CPU, render, persistence — does not run
  at all. CDP `Emulation.setFocusEmulationEnabled {enabled:true}` fixes it.
- `wasm/shell.html` and `wasm/browser_files.js` are explicit `LINK_DEPENDS`
  entries. Editing either relinks the browser bundle; touching an unrelated
  C++ file is unnecessary. Serve the rebuilt bundle when checking changes.


The symbols stay declared so every caller still links — only the
implementation degrades. **Rule for editors of these two files**
(`Pom2Build.h`, the `POM2_HAS_SOCKETS` comment): guard host-socket code with
`#if POM2_HAS_SOCKETS`, **not** `#ifndef __EMSCRIPTEN__` (the latter
silently assumed "not a browser therefore POSIX", which broke the
Windows build); new socket calls must have a no-socket branch
returning a safe sentinel (`false`/0/empty), not `#error`.

**Asset resolution**. Under Emscripten the CWD is `/`; the manifest preloads
resources at `/roms`, `/fonts`, `/pic`, `/bundled_disks` and `/floppyemu`.
Ordinary relative asset probes resolve there through `ResourcePaths`.
`/persistent` is a separate IDBFS mount for settings/layout and automatic
session checkpoints. It is not an extra ROM search root, and preloading
resources does not make later writes to their MEMFS paths durable. Session
import reconstructs embedded firmware/media without installing ROM files.

**Known gaps** (tracked in `docs/backlog/wasm.md`):

- No touch input on mobile (GLFW3-EM doesn't synthesise
  touch→mouse outside the canvas) — WASM-002.
- Audio worklet latency not tuned — WASM-003.

**Browser desktop file drops.** `glfwSetDropCallback` is registered in
`main.cpp` for native and WebAssembly builds. With `-sUSE_GLFW=3`,
Emscripten's GLFW library installs `drop`/`dragover` handlers on the canvas,
reads dropped files with `FileReader`, writes them to MEMFS under
`/.glfw_dropped_files/`, then calls `glfw_drop_callback`.
`MainWindow::onFileDrop` queues the paths; `processDriveRackFileDrop`
mounts a file on the targeted empty drive without rebooting, or routes a
non-drive drop through the existing classify/mount/boot path. Occupied or
incompatible drive targets are refused rather than redirected.

This path predates the explicit local-file selector below. It does not use
`BrowserFiles::Disk` or that selector's 64 MiB upload check and unique
`/uploads/disk-N/` directories. GLFW uses filename-based virtual paths;
repeated basenames can replace an earlier dropped file in MEMFS. The format
loaders retain their own bounds. Dropped copies are temporary; supported
sessions/Automatic resume preserve media through the usual contract.

**Browser file/session workflow.** `BrowserFiles` and
`wasm/browser_files.js` implement three local-file selections. The numeric
`BrowserFileKind` values are the C++/JavaScript callback contract:

| Kind | Limit | Virtual destination and use |
|---|---|---|
| `Text` (0) | 1 MiB | `/uploads/listing.txt`, consumed by the paste dialog |
| `Session` (1) | 32 MiB | `/uploads/import.pom2session`, validated and reconstructed before replacing the live machine; removed after the attempt |
| `Disk` (2) | 64 MiB | A fresh `/uploads/disk-N/` directory and sanitized filename, retained for mounted-media write-back and session capture |

`chooseBrowserFile` is nonblocking and returns false while the picker is busy,
while a previous result is pending, or on a native build. Results are consumed
on the UI thread by `MainWindow::renderSessionFileDialog`. The disk selector
accepts `.dsk`, `.do`, `.d13`, `.po`, `.nib`, `.woz`, `.moof`, `.2mg`, `.hdv`
and `.image`. JavaScript checks size/extension before upload; the normal
classifier and media loaders still validate format, drive compatibility and
their own size bounds. The upload size is checked again after `arrayBuffer`.

**File > Import disk and boot...** routes through `insertAndBootImage`.
An empty drive's Insert action saves its target/profile and routes the result
through `insertDriveRackImage`/`mountEmptyDrive`, without booting. A changed
profile is rejected; the mount helper rechecks drive availability, type and
occupancy. A second upload, even with the same name, never overwrites the
first virtual file. The original local file is not modified.

`/uploads` and `/.glfw_dropped_files` are MEMFS, outside `/persistent`:
ordinary media autosave updates
the virtual copy but does not persist it to IndexedDB. `Save session...`
downloads supported media with the machine. `BrowserSessionStore`, driven
by `MainWindow_SessionFiles`, checkpoints supported machines every ten seconds
and at page hide when automatic resume is enabled. Reconstruction restores
the embedded machine/firmware/cards and keeps media detached from their
original files. Session bounds/device restrictions remain independent of
the disk-upload limit. This is distinct from the settings/layout heartbeat
above; see the [v7 contract](docs/session-format.md) and
[browser import instructions](docs/USER-GUIDE.md#browser-disk-import).

**CI execution.** `ci.yml`'s `wasm` job builds with `./build_wasm.sh`, checks
the artifacts and runs `tools/wasm_persistence_smoke.mjs` against Chrome.
The smoke checks text upload, //c audio-card presence, tab pause/resume,
setting persistence and exact session reloads, including reconstruction from
a different startup profile and source-free writable floppy/HDV media. It also
imports and boots a NIB through the File menu, imports another same-name NIB
into the empty second drive while paused, verifies that drive 1 is unchanged
and checks that both media enter the session archive. The DOM/FS test
`tools/browser_files_test.mjs` covers bounds, cancellation, extension filtering,
filename sanitization and upload-directory collisions.
The workflow declares these checks; candidate CI results still need to be
recorded independently. The `pages` job deploys the browser build from main.

---

## Performance & profiling

The measurements, the optimisations already applied and the PGO/LTO build
recipe live in their own document — **[`docs/PERFORMANCE.md`](docs/PERFORMANCE.md)**.
Read it *before* touching anything on the hot path: it records what was tried,
what it was worth, and — for the items deliberately left alone — why.

The short version of the tooling:

- **`pom2_bench`** (`src/pom2_bench.cpp`, target `pom2_bench`) is the
  deterministic subject. N frames of `cyclesPerFrame`, no threads, no audio
  device, no sockets, no wall-clock pacing → two runs retire the same
  instruction count. It prints FNV-1a hashes of RAM and of the framebuffer;
  **those hashes are the contract**: an optimisation that moves one is a
  behaviour change — the emulation is deterministic down to the cycle count,
  so a pure optimisation cannot move them. (Determinism, not cycle-accuracy:
  the core is instruction-stepped, with sub-instruction cycle offsets only
  where a device needs them — [§ CPU](#cpu).) `pom2_headless` is a telnet
  console and cannot be used for this.
- **callgrind** over that binary, `--auto=yes` for line-level attribution.
  Profile *two* shapes at least — the hot spots with the drive spinning and
  without it are not the same code.
- **PGO** is the largest single lever and touches no emulation code:
  `packaging/raspberry/build_native_pi.sh --pgo`. Two failure modes there cost
  the entire gain *silently* (`.gcda` naming by absolute object path; the
  training driver and the shipped binary being different CMake targets over the
  same sources) — both are closed in the script and explained in the doc.

Current hot spots, for orientation: `DiskIICard::lssSync` +
`DiskImage::getNextTransition` dominate any disk-active workload;
`M6502::executeOpcode` and `Memory::advanceCycles` dominate the rest.

**`M6502::step()` gets one epilogue, and it is not a style preference**
(2026-09-07, [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md) § 10).
The interrupt-split fix of round 2 gave the hottest function in the emulator a
second inlined `advanceCycles`, a second exit and a per-instruction
`debugHook_` load. That measured **+2.46 %** on every workload — a paired
bisect, 32 of 33 runs, p = 0.00003. The shape that keeps the fix and the speed
tests `interruptCycles` **first**, so `debugHook_` is never loaded on the
common path, and falls into a single tail (the end of `M6502::step`). RAM and
framebuffer hashes identical.
