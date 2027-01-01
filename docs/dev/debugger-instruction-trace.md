# Instruction trace and callgrind export

How the per-instruction trace file and the callgrind profile are produced, and what their fields mean (UI-017).

Files: `src/InstructionTrace.h`, `src/InstructionTrace.cpp`, `src/ProfileExport.h`, `src/ProfileExport.cpp`, `src/Debugger.cpp`, `src/pom2_headless.cpp`

## Instruction trace

- The Debugger knows only `InstructionTraceSink` (header-only), so every binary
  that compiles `Debugger.cpp` keeps its link line.
- `beginStep` — the one place both the run loop's `onInstruction` and F7's
  explicit step pass — calls `before(pc, bank)`, which reads the bytes through
  `peekCpuView` and the registers going IN. `onStepCompleted` calls
  `after(cycles)`, which writes the line.
- An interrupt taken instead writes `---- interrupt -> $XXXX`. An instruction
  stopped by a breakpoint is announced and never written.
- An attached trace arms the debugger like profiling: the debugged loop, and
  ~80 bytes per instruction on disk.

Format tokens, longest matched first:
`%PC %BANK %BYTES %DIS %A %X %Y %P %SP %FLAGS %CYC %TOTAL %LABEL %%`
(`%BYTES` 8 wide, `%DIS` 16 wide).

`pom2_headless`: `--trace-file`, `--trace-format`, `--profile`, `--symbols`.

## Callgrind export

`callgrindProfile` ([B] Valgrind callgrind format):

| Field | Content |
|---|---|
| `positions:` / `events:` | `instr` / `Cycles Visits` |
| `ob=` / `fl=` | the physical bank |
| `fn=` | the nearest label at or below the address, among its bank's and the bank-free labels (`DebuggerSymbols::labels`, so a cc65 `.dbg` names C functions), in the same region ($0000-$BFFF, $C000-$CFFF, $D000-$FFFF) and less than $1000 below it; else `page $XX` |

Flat costs only.

Pinned by `instruction_trace` and `headless_trace_profile`.
