# Debugger: the disassembly listing

How does the listing decide where an instruction starts, which instruction set does it decode, and what do the notes on a line mean?

Files: `src/DisasmNavigation.h/.cpp`, `src/DisasmListing.h/.cpp`, `src/AppleIoNames.h`, `src/M6502.h` (`Cpu6502Set`, `instructionSet`)

Shared by the Debugger and a Memory Viewer's code view (`drawListing`, `ListingFrame`, `ListingCursor`, `ListingHooks`).
User description: [../debugger-banks.md](../debugger-banks.md).

## Walking back is a guess; what is known wins

Going down is exact; walking BACK through variable-length code cannot be.

- **The guess**: every start in the 32 bytes before the target is decoded forward and, of the chains that land on it, the
  LONGEST CONSISTENT RUN wins: the farthest start whose instructions are all ones real code uses (no BRK, KIL, unstable
  NMOS opcode or 65C02 reserved NOP; the stable undocumented NMOS ones count as code) and cover no label. A
  one-instruction run under a table gives way to a longer run that stops one to three bytes short: those bytes are drawn
  as `.BYTE`.
- **Measured**: it steps back onto an operand byte at 1-3 of ~4 500 true instruction starts of each ROM (a majority vote
  of the chains in 16 bytes gave 25-28). `disasm_navigation` pins the figures with a recursive descent of the //e and
  ][+ ROMs as the truth.
- **Known starts** (`StartEvidence`) win over the guess: the PC, the instructions in the Debugger's history and profile,
  and the PC breakpoints, each in the bank mapped now, are starts no line may cover or start inside (the line before is
  cut to `.BYTE`). Symbol labels are softer: starts chains should not cover (a self-modifying program's labels name
  operand bytes). Built from the snapshot each frame the panel draws, so nothing runs while it is closed. A Memory
  Viewer's code view uses the PC, its breakpoints and the labels.

## The lines are kept (`DisasmWalk`, in `ListingCursor`)

- The wheel, Page Up / Down and the cursor keys move along the lines already walked: up N then down N gives back the same
  lines. Go to, a stop or the followed PC reuse the walk when they land on one of its lines.
- Going down out of data, a line that is not code (its own run is under three instructions) is cut where a run of eight
  starts inside it.
- Bytes that change under the lines (self-modifying code, a bank switch) are seen at each frame: the walk is redone from
  the first line that no longer ends where the next begins (a `.BYTE` line keeps its bytes). The anchor stays in place
  during this check. Input can precede drawing, so a scroll checks the lines it crosses first and an arrow checks the
  cached boundary it uses. This applies to the Debugger and Code windows alike.
- KNOWN starts are applied when a line is walked, not to lines kept: a breakpoint added inside a drawn line, or removed
  from where it cut one, shows once those lines are walked anew (the anchor taken outside them, or their bytes changed).
  `DisasmWalk::holds` checks lengths only.
- A line kept as data is read again when the anchor is newly put on it (Go to, the PC, a followed operand), a Known start
  inside it still cutting it. A Go to (`ListingCursor::goTo`) reads the line again even when the anchor already stands on
  it; a scroll never does, or the way back would differ. A Go to elsewhere starts a new walk.
- Shift+Up / Down nudges the anchor by one byte, by hand.

**Disassemble from here** (the line menu, both windows) and an instruction just assembled (`assembledAt_`, applied on the
next frame's bytes) make the line a whole instruction whatever is Known. Only the lines up to the next kept one that fits
change (`DisasmWalk::disassembleAt`). What the user stated comes back as a Known start (`StatedStarts`, per window, for
the session, 256 at most) while its bank is listed there and its opcode unchanged. A later statement that overlaps an
earlier one withdraws it, and a breakpoint or an old run overlapping it gives way; the PC does not, the CPU being there.

The Debugger centres its anchor; Memory Viewers keep three lines above it.

## It follows the CPU's instruction set

`pom2::Cpu6502Set` {`Nmos6502`, `Ncr65C02`, `Rockwell65C02`, `Superset65C02`} comes from `M6502::instructionSet()`, which
`applyDispatch` builds the table from, so the rule exists once.

- Apple's 65C02 is the NCR part: [B] //c Technical Reference, Appendix A (NCR 65C02 data sheet), the `$x3/$x7/$xB/$xF`
  opcodes are "NOPs (reserved for future use)", one byte, one cycle. `M6502` runs them so, and the listing and the
  assembler must decode them so, or a line's length disagrees with the PC's advance.
- A TransWarp's own 65C02 (`cmosSubstitute_`) decodes Rockwell's. Only a bare `M6502` decodes the Rockwell/WDC superset
  (RMB/BBR/WAI/STP); the `bool` overloads mean the superset.
- The Debugger panel and the Memory Viewer pass `cpu.instructionSet()`.

Pinned by `disasm_cmos`, `assembler6502` and `debugger` (listing length == PC advance for all 34 opcodes). Audit:
[parite-ow65c02](../archive/parite-ow65c02-2026-11-01.md).

## Notes on a line

**The machine's own addresses are named with no file loaded** (`AppleIoNames.h`). An absolute operand gets a note,
`LDA $C055 ; PAGE2 on (page 2)`, `JSR $FDED ; COUT`, `STA $C404 ; Mockingboard slot 4: VIA 1 T1C-L`, for the soft
switches, the language card, the monitor's entry points and vectors, ProDOS's MLI, and the registers of a Mockingboard /
Phasor or Disk II in the slot they are actually plugged in. The I/O entries describe the action; the monitor names were
cross-checked against AppleWin's `APPLE2E.SYM`. A symbol file is the program's own vocabulary and wins.

**The PC line's `aaaa:vv` note** names the cell an instruction WRITES when it writes (`previewInstruction` on the scratch
bus says whether it does; `writeCellNote`, from `Memory::debugBank(target, true)` and `peekCpuWriteTarget`):

| Note | Case |
|---|---|
| `aux0:0300:22` | RAMWRT on, RAMRD off |
| `lc2:D000:4C` | `$C081` |
| `D000:4C no write` | write-protected |

Several names at one cell: the listing's tooltip over the label or the operand's name shows them (`ListingHooks::aliases`).

## Tests

`disasm_navigation` (the walk, the beam arithmetic, `disasmFollowTarget`), `disasm_cmos`, `debugger`
(`tests/debugger_audit_cases.h`).
