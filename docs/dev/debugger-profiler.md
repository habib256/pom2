# Debugger: profile, history and interrupt load

What do the cycle profile, the 256-step history and the per-frame interrupt load measure, and when do they collect?

Files: `src/Debugger.h/.cpp`, `src/InterruptLoad.h`, `src/debugger/Debugger_ImGui.cpp`, `src/debugger/DebuggerCommands.cpp`

## Profile and history

- Opt-in; they keep the hook attached while enabled. Disabling pauses collection without clearing the results. A
  reset/rewind clears the measurements (a [Step Back](debugger-step-back.md) does not); breakpoints and conditions
  survive.
- The profile includes IRQ/NMI-entry-only steps and separates physical banks at the same 16-bit PC. The UI requests the
  twenty entries with the largest accumulated cycle counts; the profile retains the other addresses.
- History records the pre-step code bank and the post-step registers, 256 steps. Explicit stepping uses the same
  attribution without changing step cycle/IRQ timing.
- File exports: docs/dev/debugger-instruction-trace.md § Instruction trace and callgrind export.

## Interrupt load per frame (`InterruptLoad.h`)

The share of each video frame spent inside IRQ/NMI handlers, fed by the debugger while profiling is on, shown under the
profile table.

- The handler is followed from `M6502DebugHook::onInterruptEntered` to the step where SP climbs back to its pre-entry
  level, so an unmodified disk measures. The idea is French Touch's: their AppleWin fork (branch `extended_debugger`,
  commit `2e8e150f95`, 2020-10-22) draws the same bar, but the guest must bracket its code with writes to `$C066-$C069`
  ("FT Monitoring Card"; POM2 reads that protocol too, see [debugger-heatmap.md](debugger-heatmap.md)).
- Each instruction is charged whole to the video frame it starts in (`Memory::videoCycleAt`, the beam's clock); the
  denominator is the CPU cycles that frame ran. Nothing on the fast loop.

Pinned by `interrupt_load`: one IRQ per frame into a handler of exactly 5N + 14 cycles; every completed frame must report
exactly that.
