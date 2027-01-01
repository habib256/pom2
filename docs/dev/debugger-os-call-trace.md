# OS-call trace (`OsCallTrace`)

How POM2 decodes and pairs the operating-system calls a guest makes (ProDOS, CP/M, SmartPort, Pascal, Monitor, Applecorn, CP/M-65, Disk II head), and how to switch it on.

Files: `src/OsCallTrace.h`, `src/OsCallTrace.cpp`, `src/OsCallTrace_Guest.cpp`, `src/CardTraceSink.h`, `src/Debugger.cpp`, `src/SlotBus.cpp`

```
MLI  $08F3 OPEN "QUIT.SYSTEM" buf=$1400 -> ref=1
MLI  $0800 GET_FILE_INFO "atinit" -> ERR $46 file not found
BDOS $94C3 F_SFIRST ????????.??? -> A=$00
```

Idea and call tables after izapple2's `traceProDOS.go` / `traceCpm.go`. The
sources of each calling convention are at the head of `OsCallTrace.h`.

## Switches

- `EmulationController::setOsCallTrace(pom2::OsTraceKinds)`, under the lock.
- The Debugger panel's "OS calls and traces" section (copy to the clipboard).
- `pom2_headless --trace-mli/-bdos/-sp/-pascal/-monitor/-disk` print to stderr
  (a ][ / ][+, or a //e with `--iie`).
- `os_trace_probe` (`probes` target) boots a //e enhanced on a 5.25" or 3.5"
  disk with any of them.

4000 lines are kept. A time jump drops the open calls. Any 6502 trace arms the
Debugger hook (`OsCallTrace::any6502`). The field is `pascalBios`, not `pascal`:
that is a macro on Windows.

## Pairing

- A call is caught at its entry (`$BF00`, Z80 `$0005`) and closed when the CPU
  reaches the return address *at the stack depth the call returns with* (MLI:
  JSR + 6, SP + 2; BDOS: the pushed word, SP + 2). A nested call, an interrupt
  or an inline-argument routine therefore cannot close it early — except a
  nested call made from a HIGHER stack (a CP/M 3 RSX), which closes the outer
  one as `(no return)`.
- A call the stack passes beneath without returning is printed `(no return)`;
  MLI QUIT and BDOS 0 are printed at entry. Reaching the return address at the
  right depth *is* a return, whatever got the CPU there.
- **One offer per instruction, for every 6502 decoder.** `offer6502` drops an
  offer at the same (pc, SP) as one not yet retired (`retire6502`, from
  `onStepCompleted`): a stop then Run, or an explicit step after a breakpoint.
  An interrupt entry stacks the pending offer so the same (pc, SP) after the RTI
  is dropped once (`interrupted6502`). Without it COUT prints `OOKK` for `OK`
  under a breakpoint at `$FDED`. Explicit steps offer too (`beginStep`).

## Decoders

**MLI** rides the Debugger hook: `Debugger::armed()` includes it, so it puts the
CPU on the debugged loop only while it is on.

**BDOS** is a `pom2::Z80Observer`.
- The Z80 core calls it before each instruction (not for an interrupt entry, a
  HALT cycle or the opcode behind a DD/FD prefix): one pointer test per `step()`
  when unset. `SlotBus::setZ80Observer` hangs it on every card's `z80Core()`,
  and on any card plugged later.
- It reads through `Z80Bus::z80Peek`, which the SoftCard (6502 space), the ALS
  card (its Apple window) and the SoftCard II (its boot-mode latch) override so
  a trace never takes a byte or stamps an access.
- The SoftCard II replays a stalled instruction: a second entry at the same
  depth with the same return address is ignored. Its boot mode, which runs bytes
  from the latch, is not offered to the trace.
- The calls in flight are kept per Z80 (keyed on the `Z80&` the observer is
  handed): two card Z80s running CP/M at once (a Premium SoftCard //e beside an
  Applicard) each pair their own.

**SmartPort** (`SP`). Entry = a 6502 instruction at `$Cn00 + $CnFF + 3` of a page
whose ID bytes say SmartPort (`$Cn01/03/05/07` = `$20/00/03/00`), read in the
CPU's view, so INTCXROM and the //c's own `$C500` count as they do for the fetch;
the ProDOS entry at `$CnFF` is not a call. Same inline shape as the MLI (`JSR` /
cmd / list), with a 4-byte list pointer when the command has bit 6 (the extended
set, printed `.X`). Result: A / C, X/Y the byte count; a bus STATUS (unit 0) shows
the device count, a DIB (code 3) the name and size. The check runs only for PCs in
`$C100-$C7FF`.

**Apple Pascal BIOS** (`PASC`). The system keeps the BIOS table's address at
`$EC/$ED`; a PC on an entry (offset a multiple of 3, up to 60) is logged with its
arguments: A for the character and unit, the stack for CINIT and the block calls.
- Entries only: the BIOS goes back through the p-machine. CREAD/CWRITE are left
  out (every keystroke and character), as izapple2's `tracePascal.go` does, whose
  table this is.
- The table must look like one: its first three entries the same `JMP` or `JSR`.
  Pascal 1.1's sits at `$FF00` in the language card and is `JSR $FF9E` ×n,
  dispatching on the return address. Without that test the power-on pattern
  (`$EC/$ED` = `$FF00`, the Monitor ROM) logs a phantom PSUBDRV.
- On the 1.1 boot disk the trace shows `DINIT drive=4`, then
  `DREAD … block=2 len=2048` (the directory, blocks 2-5), which confirms
  izapple2's block / length / buffer layout; the unit (A) and drive words it marks
  as unsure read 0 there.

**Monitor** (`MON`), after izapple2's `traceMonitor.go`.
- COUT (`$FDED`, while it holds `JMP (CSW)`) is collected into one line per CR;
  each GETLN (`$FD6A` / `$FD67` / `$FD6F`, `LDA $33` checked) is paired with its
  line (`$0200`, X long).
- Integer BASIC prints its own prompt and enters the key loop directly (`$E3CE`:
  `TYA` / `TAX` / `JSR $FD75`), so a `$FD75` with no call open at that stack depth
  is logged as `NXTCHAR`, its prompt taken from COUT.
- GETLN's own output (its prompt, the key echo) is not program output and is kept
  out. DOS 3.3 runs a command at the echo of its CR and hands back an empty line,
  the buffer cleared: the echo then says what it took
  (`-> "" (DOS took "CATALOG")`).
- A GETLN the stack unwinds past is closed `(not returned)`: while one is open the
  step watches SP, since an open call that never closes would hide every later
  line.
- DOS's own CATALOG printing bypasses `$FDED` and is not seen.

**Disk II head** (`DISK`) speaks through `CardTraceSink` (a pointer on
`SlotPeripheral`, hung by `SlotBus::setCardTrace`; unset, one test per `$C0nX`
access). `DiskIICard::handleSwitchAccess` compares the state an access found with
the one it left.

| Line | When |
|---|---|
| `seek a -> b` | consecutive steps one way, closed by the data latch, a turn, a drive change |
| `recalibrate` | the head held against track 0 while the phases sweep (the boot PROM's and RWTS's recalibration), with its bounce count |
| `motor on` | the spindle starts |
| `motor stopped` | the 556 runs out (`DiskIICard_Cycles.cpp`); RWTS commands the motor off after every sector and the drive turns through the next one, so the commands themselves are noise |

**Applecorn** (`MOS`, `OsCallTrace_Guest.cpp`). While RAMRD is on, the entry into
the MOS kernel ($D000+) from below $C000 is a call, named through the page-2
vectors and the `$FFxx` block; the way back out is its result. Language (`$8000`)
and service (`$8003`) entries too. Console calls are left out. Checked on Applecorn
0.54: `OSWORD 0 … "PRINT 6*7"`, `OSCLI "*CAT"` with ProDOS's directory read under
it (MLI on at the same time).

**CP/M-65** (`CPM65`). izapple2 hard-codes the entries of one build; they move with
every build, so POM2 recognises them by their code at the PC: the BDOS ENTRY
prologue (`STA/STX param, JSR, JSR icall, JMP`, icall's `LDA,Y PHA LDA,Y PHA RTS`
checked through the JSR) and the BIOS's `jmpdispatch` over a 16-entry table that
follows it (a driver's strategy routine dispatches the same way over a table
elsewhere). BDOS calls pair with their return (A, X, C; READ_LINE shows the line);
BIOS SETSEC / SETDMA fold into the READ / WRITE line. Console calls are left out.
Checked on the CP/M-65 //e disk: `READ_LINE -> "DIR"`, `FIND_FIRST` / `FIND_NEXT`.

## Tests

`os_call_trace`: stub MLI, BDOS, SmartPort dispatch, Pascal table, Disk II head,
Monitor, Applecorn and CP/M-65 shapes, no-return cases, two Z80s, observer
propagation. Checked by hand on ProDOS 2.4.3, DOS 3.3, SoftCard CP/M 2.2, Apple
Pascal 1.1, Applecorn 0.54 and CP/M-65.
