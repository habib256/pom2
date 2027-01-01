# Debugger: architecture, the CPU hook, where a stop happens

How is the debugger wired to the CPU, where exactly does the machine stop, and what does it cost when nobody debugs?

Files: `src/Debugger.h/.cpp`, `src/M6502.h` (`M6502DebugHook`), `src/EmulationController*.cpp` (run control), `src/debugger/` (panel and commands), `src/SessionDebugger.h/.cpp`

| Page | For |
|---|---|
| [debugger-breakpoints.md](debugger-breakpoints.md) | BP / BPMR / BPMW, gates, run to beam, Break on BRK, how memory watches stay free, the Watch window |
| [debugger-step-back.md](debugger-step-back.md) | Step Back, Run Back, replay barriers |
| [debugger-replay-witness.md](debugger-replay-witness.md) | The check behind a replay, card by card; what a replay may not touch |
| [debugger-listing.md](debugger-listing.md) | Disassembly walk, instruction sets, operand notes |
| [debugger-symbols-source.md](debugger-symbols-source.md) | Symbol files, cc65 / ACME source maps, assembler, patching a named bank |
| [debugger-profiler.md](debugger-profiler.md) | Profile, history, interrupt load per frame |
| [debugger-panel.md](debugger-panel.md) | The panel: layout, keys, header, cycle counter |
| [debugger-beam-inspector.md](debugger-beam-inspector.md) | Beam view, slow motion, Beam Inspector, burst per line |
| [debugger-memory-viewers.md](debugger-memory-viewers.md), [debugger-heatmap.md](debugger-heatmap.md), [debugger-heatmap-window.md](debugger-heatmap-window.md) | Memory windows |
| [debugger-mcp.md](debugger-mcp.md) | Debugging from an MCP or DAP client |
| [../debugger-banks.md](../debugger-banks.md) | Bank syntax, source maps, assembler syntax (user side) |

The debugger serves both application development and POM2 diagnostics: breakpoints, register predicates, single step,
frame-aware step over / out, run to cursor, bank-qualified symbols, per-bank/PC cycle profiling, a 256-step register
history. Variable inspection remains separate work.

## Layering

- `M6502.h` declares `M6502DebugHook` (a pre-instruction stop callback and a completed-step callback); `Debugger`
  implements it, so the CPU does not depend on the concrete debugger. `EmulationController` owns the debugger and the
  run-control operations.
- `Debugger_ImGui_Machine.cpp` captures the paged CPU view and its bank map under ONE controller lock. Rendering, symbol
  reads and source file reads happen outside that lock.
- `DebuggerCommands.cpp` handles PC changes, assembler writes, ROM restoration, breakpoint edits, profiling, history and
  OS tracing without ImGui. **Call these commands with no lock held.** `tests/debugger_edits_test.cpp` exercises them
  headlessly.
- The panel owns the instruction trace file and attaches or detaches the sink under the lock; file opening and closing
  happen outside it.
- `Memory` reports watched accesses through `MemoryWatchSink` rather than calling `Debugger`: `Memory.cpp` is linked into
  two dozen test binaries and a benchmark that must not pull the debugger in.

## Where the stop happens

- `runCpuSlice` is the single funnel of both drivers (worker thread, WASM RAF tick), so the check lives there once. The
  worker's inner loop re-reads `mode` at the top of every iteration: parking inside the funnel stops the machine within
  one 4096-cycle chunk.
- If a DMA claimant releases the bus before exhausting the chunk, its consumed cycles are retained and the remaining
  budget enters the same 6502 path, hook/hit reconciliation and stop publication included.
- The WASM frame loop rechecks the run mode between chunks, so a one-shot stop cannot detach itself and then run the rest
  of a browser frame.

**A breakpoint stops BEFORE its instruction.** The hook is called with the PC on an instruction that has not run: the
registers show the state going *in*. Two consequences:

- Resuming grants the current PC one instruction of amnesty (`armResumeFrom`), or Run re-triggers the same breakpoint for
  ever. The amnesty is spent when that instruction EXECUTES (`onStepCompleted` at its pc), not when it is offered: an
  IRQ/NMI taken at that boundary runs its handler first and the instruction is offered again after the RTI. Spent on the
  offer, a level-triggered IRQ still asserted would re-stop Run for ever with nothing executed (DBG-1;
  `testResumeAmnestySurvivesAnInterrupt` and the bank cases). `stepSkipFirst_` follows the same rule.
- "Check before the instruction at PC" and "check after the previous instruction" differ only for a breakpoint on the
  entry PC of a run (run to cursor on the current line, a loop re-entering its head): `debugger` breaks on `kStart`, and a
  hook moved after `step()` fails it.

**Every reset verb drops the latched hit**: `hardReset`, `softReset`, `coldBoot` and `bootFromSlot` call
`clearForTimeJump()`, as a rewind does. Otherwise the next Run spends the amnesty at the *post-reset* pc and skips a
breakpoint at the entry (`testResetClearsTheLatchedStop`).

## Cost when nobody is debugging: none, measured

- `M6502::run` picks between two loops once per *call*: one branch per 4096-cycle chunk. Three `pom2_bench` workloads,
  identical RAM hashes, no measurable change ([PERFORMANCE § 8](../PERFORMANCE.md)). Completed-step hooks exist only on
  the debugged loop. `syncDebugHook()` keeps the hook detached until something is armed.
- **An idle hook is detached at the next run slice.** `M6502::step` gates its interrupt-entry split on
  `debugHook_ != nullptr`, **not** on "is anything armed", and the split hands the entry's 7 cycles to
  `memory->advanceCycles` in two advances instead of one. That moves the sub-instruction phase every lazily-synced
  peripheral derives from (Mockingboard/Phasor T1, Disk II LSS, video beam): the phase OLDSKOOL races against.
  A step-over or run-to-cursor attaches the hook, and its transient is dropped by `setMode(Mode::Stopped)`, which
  deliberately does not re-sync (it must not take the lock). `EmulationController::runCpuSlice` therefore reconciles: two
  relaxed loads per 4096-cycle chunk, once per transition, covering every resume path (toolbar Play, Machine ▸ Run, the
  palette, the kiosk menu). Pinned by `debugger` and `mockingboard_t1_irq_phase`.

## Stepping

- Step over / out follow actual RTS and stack frames: inline ProDOS and SmartPort arguments do not have a PC+3 return
  target. A temporary restoration of SP while a callee examines inline data is not mistaken for a return. Recursion,
  stack wrap and interrupts around RTS are covered by `debugger`.
- **Step Over decodes the CPU's own view**: `debugStepOver` reads `peekCpuView`, the side-effect-free view the listing
  uses, never `peekMainRam`; the CPU often fetches from Language Card RAM, aux under RAMRD or a RamWorks bank
  (`testStepOverDecodesTheCpuView`).
- While a card's processor holds the bus, the unit of Step is one instruction of that processor:
  [debugger-step-back.md](debugger-step-back.md).

## `peekCpuWriteTarget` and the language card

It resolves the card through its **write latch**: the card has two independent latches, and every //e reset, and a
][/][+ power-up, leaves writes enabled with ROM still mapped for reads ([B] Sather UTAIIe pp. 5-23/5-24; MAME
`apple2e.cpp:1239-1242 @ mame0289`). The Memory Viewer's undo record is built from this function. The RAM half of the
decode is one function, `Memory::languageCardRamPeek` (bank at `$D000`, the shared 8 KB, main vs the ALTZP trio), used by
the read path and the write target; `pom2_bench` within ±0.8 %, hashes identical. Pinned in `debugger`.

## Sessions

The debugger's state, switched-off flags included, is saved in the `DEBUGEXT` record (`SessionDebugger.h`). An
`lc2:$E000` key in a session is read into `lc0:$E000`.

## Tests

`debugger` (with `tests/debugger_gates_cases.h`, `debugger_audit_cases.h`, `debugger_banks_cases.h`,
`debugger_cc65_cases.h`, `debugger_instruction_cases.h`), `tests/debugger_edits_test.cpp`, `card_snapshot_contract`,
`disasm_navigation`, `disasm_cmos`, `acme_report`, `interrupt_load`, `beam_view`, `cli_runner`
(`testLoadIntoANamedBank`), `ai_control_server_smoke`, `tests/pom2_dap_test.py`. ImGui focus, tooltips and panel layout
are untested; their decisions (`FocusIfOpen`, the aliases, `writeCellNote`) are.
