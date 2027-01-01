# Debugger: breakpoints, memory watches, the Watch window

What can stop the machine, under which conditions, and why does an armed or un-armed memory watch cost what it does?

Files: `src/Debugger.h/.cpp`, `src/MemoryWatch.cpp`, `src/MemoryWatchSink.h`, `src/Memory.h/.cpp`, `src/DebugAddress.h`, `src/DebugAddressMenu.h`, `src/DebugExpression.h`, `src/DebuggerWatchList.h`, `src/debugger/Debugger_ImGui_Breakpoints.cpp`, `src/debugger/Debugger_ImGui_Watch.cpp`, `src/debugger/DebuggerWatchFrame.cpp`

## The words

| Name | What it does |
|---|---|
| **BP** | stops on the PC, before the instruction |
| **BPMR** / **BPMW** / BPMRW | stops on a read / a write / either (AppleWin's names); the row shows the byte there now |
| **Watch** | a value looked at; stops nothing |

The engine keeps `Watch*` names for memory breakpoints (`setWatchpoint`, `Reason::WatchRead`); only the interface says
BPMR / BPMW. One list holds all breakpoints; the panel defaults to BP. Un-armed, all are free; an armed BPMW stays free,
an armed BPMR costs while armed.

**Created bare, conditioned afterwards.** A right click on a listing line (break here / when the operand is read /
written, watch the operand, run to here, set PC) or on a Memory Viewer byte (`DebugAddressMenu.h`) creates one; the
"When" cell of its row opens the editor. A menu only records the pick; it is applied with no lock held
(`Debugger_ImGui::applyAddressAction` takes the lock itself).

**Add on a range** replaces the access mask, while Add on a single byte
combines read and write requests. Both enable existing stops and retain
their gates. Validate the range before enabling any byte. Symbol tracking
uses the same physical cell for naming, observing and looking up a stop,
including inverted A15 accesses and the shared language card area above $DFFF.

### Reading the Add field

`parseStopInput` in `src/debugger/DebuggerStopInput.h` resolves both
ends through `DebuggerSymbols::resolveLocation`. The start also returns
the name actually selected for tracking across builds. This preserves a
typed alias such as `aux1:draw::loop` and avoids binding an explicit
numeric literal to a same-spelled name elsewhere. An exact label containing
`..` takes precedence over splitting a range. PC breakpoints accept a
single location. A banked range end must match the physical cell reached
from the starting bank at that address. For example, `lc1:DFFF..lc2:E000`
can cross into the shared area, while `lc1:D000..lc2:DFFF` is refused.

## Gates (`Debugger::Gate`, `gateOpens`)

- **Beam**: any breakpoint may require the beam inside a V and H window (`BeamPosition.h`'s numbering; minimum above
  maximum wraps).
- **Byte**: a memory breakpoint may test the byte read or written.
- **Passes**: both kinds may let N qualifying passes go by; every breakpoint counts its passes. On a read-and-write
  breakpoint the read and the write each keep a pass.
- **Registers**: a predicate compares A/X/Y/P/SP/PC with `==`, `!=`, `<`, `<=`, `>`, `>=` (unsigned, the panel's value is
  hexadecimal), or is an expression over registers, symbols and memory (`DebugExpression.h`). One condition is stored per
  address/bank.

A PC breakpoint is judged at the instruction's first cycle, a memory one at the cycle of the access
(`videoAccessCycle`): "stop on a write to `$C054` outside horizontal blanking" is one row. `Hit` carries that cycle and
the banner prints it.

What counts as a pass:

- An arrival however it is made: stepped through by hand, or landed on by a transient.
- An NMOS read-modify-write reaches the hook twice (the dummy write of the old value, then the result): the gate judges
  the SECOND and takes back the pass and the stop of the first, so `INC $10` is one pass and "written == $05" does not
  fire on a byte that ends `$06`. A 65C02's dummy cycle is a second READ: same rule, one read.
- A pass counted for an instruction an interrupt then took the place of is taken back (`onInterruptEntered`): it is
  offered again after the RTI.
- The debugger's own writes (Memory Viewer, assembler: `patchMemory`) are no access at all.

## Run to the beam

`Debugger::setRunToBeam` / `EmulationController::debugRunToBeam`: a transient stop at the first instruction boundary at
or after an absolute beam-clock cycle, up to one instruction late, never early. It names a time, not an address, so it
also fires while a card's processor holds the bus (`beamStopDue`, asked between the card's instructions;
`Hit::busMaster`). Offered by the [Beam Inspector](debugger-beam-inspector.md): Next line, Next frame, VBL, a right click
on the picture or on a row of the switch list.

## Break on BRK

`Debugger::setBreakOnBrk`, `Reason::Brk`; Breakpoints tab; setting `debugger_break_on_brk`, set on the Debugger under the
lock in `MainWindow_Panels.cpp`. Decided in `Debugger::onInstruction` from `peekCpuView(pc) == $00`, after the amnesty
and the breakpoints: one more term of `armed()`, so off, the CPU stays on its own loop
([PERFORMANCE § 8.2](../PERFORMANCE.md): no branch in `M6502`). While the option is on, `debugResume` arms the resume
amnesty on a stop at a BRK, whatever made the stop, so Run executes it; F7 goes through `beginStep`, which never stops.
`GET /cpu`'s `break_hit` counts it.

Trap: a card whose `$C800` window has no `peekExpansionRom` reads as `$00`, lists as BRKs and stops here on every instruction.
`AppleScsiCard::peekExpansionRom` reads the same cell as `expansionRomRead`, without side effect (`apple_scsi_firmware`).

## Banks

- An unqualified watch fires for any physical bank mapped at its address; a bank-qualified one filters the resolved
  access bank, including `ignored` for disabled Language Card writes. It fires on the access, including a write the
  machine then drops. Memory reports the bank before soft-switch side effects can change the mapping.
- **`$E000-$FFFF` is the card's one shared 8 KB**: every access there reports segment 0 (`Memory::debugBank`).
  `physicalCell` (`DebugAddress.h`) gives segment 0 for a Language or AuxLanguage bank at `$E000` up, so a breakpoint,
  a watch, a range `lc2:D000..FFFF`, a label `foo = lc2:$E000` and a source-map row all name the reachable cell.
  `DebuggerSourceMap::appendCells` cuts a row at `$E000`; the VS Code adapter (`tools/vscode-pom2/pom2_dap.py`,
  `cell_bank`) keys its table the same way. Pinned by `testLanguageCardHighRamUnderABankName` and
  `tests/pom2_dap_test.py`.

## Write watches: free, by leaving the fast path

Numbers: [PERFORMANCE § 8.2, § 8.3](../PERFORMANCE.md). A pointer test at the top of `memRead`/`memWrite` measured
**+13.4 % / +16.5 % / +9.2 %** and was rejected. Instead the watch **removes the address from the fast path**: `memWrite`
already consults a per-address `writable[]` byte, so arming clears that byte and the write falls into `memWriteSlow`,
which reports it and performs it with the REAL permission, shadowed beside the armed bit in `Memory::writeWatch_` (empty,
and allocated, only while somebody is debugging). Three `pom2_bench` workloads: no change, identical hashes.

Three rules (`testWriteWatchStopsAndTheWriteLands`, `testWatchDoesNotUnprotectRom`, `testRestoreIgnoresTheDiversion`):

- **The write must still land.** Forgetting the shadow corrupts the machine silently.
- **The diversion must not invent permission.** A watch on a ROM address reports and still drops the write;
  `markRomRegion`, which a profile switch calls while a watch may be armed, updates the shadow, not just `writable[]`.
- **A state restore must ignore it.** `restoreMainRam` skips non-writable cells to protect the ROM mirror; it consults
  `ramWritable()`, so a watched byte is not the one cell a rewind refuses to restore.

`$C000` and above needs no diversion (those writes already reach `memWriteSlow`): soft switches, slot I/O and the
language card are watchable for free.

The stop lands at the first instruction boundary AFTER the access, so `Hit::pc` (latched by `onInstruction` as `curPc_`)
names the instruction that *wrote*, while the live PC is the next one. The stop banner shows both.

Arm / disarm bookkeeping lives in `MemoryWatch.cpp`, linked beside `Memory.cpp` everywhere: a concern of
its own, and the file-size ratchet refuses to let `Memory.cpp` grow. The two hot-path pieces stay
in `Memory`: the `writable[]` test in `memWrite`, and the `memReadSlow` report wrapper, whose slow body is force-inlined.

## Read watches: one flag, folded

`memRead`'s fast path has no per-address table. `Memory::readDivert_` is true while ANY read watch is armed; every read
then falls through to `memReadSlow`, which performs it and reports the watched ones (`Memory::readWatch_`, one byte per
address, empty until the first arm).

- The flag is never *tested* on the fast path (a test measured +7.2 %). It is folded into three derived bytes that replace
  existing tests: `plainRead_` for `!iieMode || testMode`, `iieFastRead_` for `!bankTrace_`, `romFastRead_` for
  `!iicProfile_`, kept current by `refreshReadFastFlags()` at every writer of a source flag.
- Cost: un-armed none (+0.0 % / −3.0 % / −0.5 %); armed +11 % to +55 % by workload. Numbers and the two traps (the flag
  test, the un-inlined slow body): [PERFORMANCE § 8.5](../PERFORMANCE.md).
- It fires on the bus ACCESS, after the read, opcode fetches included (a watch on `$FBB3` answers "who checks the ROM ID
  byte") and soft-switch reads included, with their side effects. The Memory Viewer uses `snapshotCpuView`, without bus
  side effects, and never fires one.

Pinned by `testReadWatchStopsAndTheReadHappened` (stop, reader named, value, opcode fetch, soft switch, disarm reopens
the fast path) and `testUnwatchedReadDoesNotStop`.

## The Watch window

Panel `panel.watch`; list in `DebuggerWatchList.h`, persisted as `debugger_watch_list`. Byte / 16-bit word / binary,
highlighted when it changed since the previous stop (running: since the previous UI frame). It reads through
`Memory::peekCpuView` and arms nothing, so the CPU stays on its fast loop.

`DebuggerWatchFrame.cpp` samples it independently of the listing: cycle count, execution mode and all values in one lock.
A bank-qualified entry has a value only while that bank is the one mapped; for a word, both bytes must belong to that
bank. The high byte of a zero-page pointer at `$FF` comes from `$00`.
