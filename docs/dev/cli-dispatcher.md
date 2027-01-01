# Command line: phases, program loads, run state

What runs when on POM2's command line, and how do `--load`, `--run`, `--break` and `--stop` behave?

Files: `src/CliDispatcher.h/.cpp` (parser), `src/CliRunner.cpp` (deferred actions), `src/ProgramLoad.h/.cpp`, `src/main.cpp`, `src/pom2_headless.cpp`, `src/HangupSignal.h`

The flag list: [machine reference](../machine-reference.md#cli); `printUsage()` is the source of truth.
`--mount`, disks and quick slots around a session: [cli-session-sequences.md](cli-session-sequences.md).
Positional disk and kiosk: [cli-kiosk.md](cli-kiosk.md).

## Three phases

**A** parse (`CliDispatcher`, no `EmulationController` dependency, so unit-testable) → **B** pre-boot (preset, ROM, display,
speed) → **C** deferred actions after the boot (`CliRunner`: load, snapshots, sessions, tape, paste, run, break, step).

- Actions are submitted in order; a reported failure stops the sequence.
- **Execution is asynchronous**: `--step N` queues a count through `requestStep` and goes on, so a save after it is not a
  guaranteed post-step checkpoint. `--run` resumes the worker; `--paste` queues input the guest consumes later. This is not
  a synchronous script.
- Snapshot loads need the matching machine; session loads reconstruct it ([session contract](../session-format.md)).
- **Startup mounts gate the actions** (`bootDiskSettled`): a positional disk, `--mount`, `--blank-disk` and `--prodos-folder`
  run in the frame-30 step, and the gate uses that countdown's own four conditions. A `--mount` written before any
  `--session-load` therefore always precedes the actions, whatever the frame rate, and the session replaces it.
  Without the gate the order follows the host: at 60 Hz the mounts land after a `--session-load` (and replace its restored
  disk), at 144 Hz before it.
- A disk named beside `--session-load` (`POM2 game.dsk --session-load x.pom2session`) boots, then the session replaces it;
  `main.cpp` warns. A `--mount` after the `--session-load` puts a disk in the restored machine.
- `--35-disk1/2/3` call `mountOnboard35` at startup and request no boot. They need the //c+ profile (otherwise a warning, and
  ignored), take 400/800 KiB GCR media, never select a slotted SmartPort / Liron unit, and do not enable SuperDrive MFM.
- `--trace-brk` logs the BRK state and a PC trace (`M6502::setDebugBrkTrace`).
- Numeric values go through `parseIntPositive`, the ports of `--ai-control=` and `--fujinet=` included: `8080junk` and
  `4294967376` are refused.

**Ctrl-C, SIGTERM and SIGHUP end the program normally** (`main.cpp`, `pom2_headless`, `pom2_adt`): the handler sets a flag, the
loop leaves, the quit saves run. SIGHUP is a terminal or ssh session going away (`HangupSignal.h`); one the parent ignored
(nohup) stays ignored, and once it is taken SIGPIPE is ignored too, since the log's reader may be gone. Pinned by
`headless_hangup`, on `pom2_headless`.

## The machine is held between the actions that rebuild it

`--session-load part4.pom2session --load 6000:part5.bin --run 6000` is the cross-development gesture: restore the point where
a production has loaded part 4, overwrite it, jump.

- `MachineHold` (`ProgramLoad.h`) parks the worker with `stop()` (returns once it HAS parked) at the first `--session-load`,
  `--snapshot-load` or `--load`. `--run` and `--step` take over the mode; any other end, success or failure, resumes a machine
  that was running.
- **Why**: without it the restored code runs between the restore and the load. Measured with `--cpu-max` on a //e: hundreds
  of iterations of an `INC $0301` loop, 3 runs out of 3; at normal speed 0 out of 5, a narrow window that disk turbo widens
  whenever the restored machine has a drive spinning.
- The session load goes through the UI owner's queue (`SessionLoadQueue`) and the CLI thread blocks on it, so the restore is
  complete before `--load` starts.
- Pinned in `cli_runner`: a second session saved inside the held sequence equals the first to the instruction.

## `--load`

| Form | Address |
|---|---|
| `--load ADDR:PATH` | as given |
| `--load PATH` | the file name's `#TTAAAA` tag (`HostFileTag.h`); BIN `$06` or SYS `$FF` only, a TXT's aux being a record length. Read when the action runs (`readProgramImage`), so the parser stays free of HostFileTag |
| `--load BANK:[ADDR:]PATH` | first word known to `DebugBank::parse` (`lc2:D000:part.bin`, `aux0:2000:x`): main, auxN, lcN, auxNlcN only, a parse error otherwise (`CliAction::bank`). Physical cells: docs/dev/debugger-overview.md § Debugger: architecture, the CPU hook, where a stop happens, [debugger-banks.md](../debugger-banks.md) |

`C:\x` (one letter, a colon, a separator) is a Windows path, not `$000C`; a one-letter drive and a URL scheme are not banks.

Store rules (`storeProgramImage`, shared with `POST /program/load`): main RAM below `$C000` whatever the paging;
`$C000-$CFFF` refused; `$D000+` through the language card **and read back**. The card powers up reading ROM and
write-protected, so a `--load D000:` that did not land is refused with a message naming `$C083`, and the rest of the sequence
is skipped; otherwise `--run D000` would jump into Applesoft. Pinned in `cli_runner`.

`--run` sets the PC only and clears a WAI/STP halt.

## `--symbols`, `--source-map`, `--break`

- The label table and source map belong to `Debugger_ImGui` (UI thread), so those two flags are not deferred actions:
  `main.cpp` hands them to `MainWindow::prepareDebuggerFromCli` before the first frame, symbols first (an ACME report's
  `!pseudopc` may name a label).
- `--break ADDR` is a deferred action (any bank; `Debugger::addBreakpoint` + `syncDebugHook` under the lock) and opens the
  Debugger window. `--break 6000 --run 6000` stops on the part's first instruction.
- All three take their value after a space, like `--load` / `--run`; `=VALUE` is for flags whose value is optional.

## Run state across a session, and `--stop`

User contract: [session format](../session-format.md#the-debuggers-working-state). Saved stopped comes back stopped, saved
running comes back running, a session with no record leaves the mode as it was.

- The record is the optional `RUNSTATE` core section (`SessionDebugger.h`), written whenever the `DEBUGGER` options are: the
  GUI, `/session/save`, `--session-save`, quick saves, the browser's checkpoints. Never in a `.pom2rec` or a test's plain save.
- Saved stopped, `loadSessionFile` parks the worker BEFORE the machine is replaced: the restored PC is where it stands, not
  one instruction run. A refused load restarts a machine it parked.
- A caller with a held sequence asks for the state (`SessionLoadOptions::runState`) and applies it at the END
  (`MachineHold::settle`), so a `--load` / `--mount` after the session lands on a machine standing still. Others (quick load,
  the browser's import) get the rule from the load itself.
- A save made inside a held sequence records the mode the sequence gives back (`SessionSaveOptions::stopped`).

**`--stop`** is the explicit override: the sequence ENDS stopped, wherever the flag is written.

- The Debugger opens (`prepareDebuggerFromCli`) and comes to the front on the PC (`announceDebuggerStop`, counted like a
  breakpoint stop).
- The machine is held from the first action, and a `--run ADDR` only points the PC (`pointProgramAt`): stopped at ADDR before
  its first instruction, no breakpoint left behind. `--break ADDR --run ADDR` gives the same stop with a breakpoint that
  stays; `--stop` is not sugar for it.
- Not over a `--step`, whose queued steps own the mode.
- HTTP: `"stopped": true|false` on `/session/load` and `/program/load`; both replies say `"stopped"`.

## Tests

| Test | Pins |
|---|---|
| `cli_runner` | the actions against a live machine; `testStopEndsTheSequenceStopped` |
| `cli_kiosk` | the parser: every flag's effect on the plan (table-driven); usage text and parser agree on the set of flags, here and in `pom2_headless.cpp` (source scan, `POM2_TEST_SOURCE_DIR`); `--stop`; the port parsing |
| `session_machine` | `runStateTravelsWithTheSession` |
| `ai_control_server_smoke` | the HTTP side |
