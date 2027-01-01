# Z80 core

What the Z80 core models (flags, MEMPTR, Q, block I/O), on what evidence, and what it leaves out.

Files: `src/Z80.h`, `src/Z80.cpp`, `src/Z80StateBlob.h` · users: [SoftCard](card-softcard.md), [SoftCard II](card-softcard2.md), [Applicard](card-applicard.md), [Premium SoftCard](card-premium-softcard.md), [ALS CP/M Card](card-als-cpm.md)

## Contract

- **No Apple II dependency**: all traffic goes through the abstract
  `pom2::Z80Bus` (memRead/memWrite/ioRead/ioWrite), so the test targets link
  `Z80.cpp` alone.
- Decoder = x/y/z/p/q field decomposition (z80.info/decoding.htm, the structure
  MAME's `z80.cpp` tables flatten): the LD and ALU matrices are two generic
  paths, the rest a z-keyed switch per prefix page.
- Coverage: main/CB/ED/DD/FD/DDCB pages, undocumented IXH/IXL, DD CB register
  write-back, SLL, ED NONI slots, IM 0/1/2, NMI, EI shadow instruction, HALT, R
  refresh counting, documented T-state totals.
- `step()` is the only entry point and returns the T-states consumed; budget
  pacing lives in the caller.
- **Each DD/FD prefix retires as its own 4-T `step()`**, interrupts deferred
  until the opcode (`State::pendingPrefix`). Folding the chain into one step
  would let a crashed guest in a $DD/$FD sea hold the host lock unboundedly.

**Out of scope**: intra-instruction timing beyond `busT()` (the T-state each
memory access starts at, from the Zilog M-cycle shapes, which the SoftCard and
the ALS card use to stamp their Apple accesses); IM 0 arbitrary-opcode injection
(only RST assumed: the one card that interrupts its Z80 through INT, the ALS
CP/M Card, drives RST 30, `$F7`, for both its sources, its tick and the Apple's
/IRQ, and its CP/M Plus BIOS runs with interrupts on in bank 1).

## Undocumented flags, modelled exactly

- **X/Y flags** mirror bits 3/5 of whatever byte each instruction "publishes":
  the result for most ops, the **operand** for `CP r`, an internal
  `A+value`/`A-value-H` sum for LDI/LDD/CPI/CPD. `BIT n,r` copies the full
  register, not the masked result.
- **MEMPTR/WZ**: `BIT n,(HL)` leaks WZ's high byte into X/Y, so WZ is maintained
  across every instruction that loads it (indexed EA, 16-bit loads, ADD/ADC/SBC
  16, EX (SP), jumps/calls, I/O, block ops, interrupts). zexall cannot check it
  (its harness runs `LD SP,($0111)` before every test, so WZ is always `$0112` and
  X/Y must only be 0);
  the SingleStepTests sweep compares WZ directly.
- **SCF/CCF** X/Y = `((Q ^ F) | A) & 0x28`, Q = F if the previous instruction
  wrote F, else 0: the Zilog NMOS rule ([A by report] raxoft/z80test @ c490c0ca,
  CRCs from a real 48K Spectrum; `z80_q_flags`). Young v0.91's table copies A
  alone, the NEC part's behaviour: without Q, ~22 % of the SingleStepTests `37`/`3f`
  vectors fail, on F bits 3 and 5 only. `POP AF` and `EX AF,AF'` leave Q = 0 (the
  same vectors). [F] that a DD/FD prefix and an interrupt entry do: no vector
  covers the entry; for the prefix [D] SingleStepTests z80/v1 dd 37 and fd 3f @
  ebe1875d agree, and [A by report] hoglet67/Z80Decoder's wiki ("Undocumented
  Flags", its "Update 9/7/2026", read 2026-12-23, crediting TonyB on
  stardot.org.uk; that post was not opened).

**Q needs one bit of state.** F does not change between the instruction that
wrote it and the SCF/CCF that reads Q, so `step()` stores its opcode
(`State::lastOp`) and `State::qClear()` ("wrote no flag") decodes it when asked,
instead of touching every opcode's epilogue.
In a card blob it is misc bit 7, written only when an SCF/CCF next would show it
(`State::qClearShows`): a blob of an older version reads as "Q = F", what that
version computed. Trap: MAME's expression (`z80.lst:6427-6470 @ mame0289`,
`m_f.yx_val = (m_f.yx_val & Q) | A`) does not transcribe literally: its `Q` is a
derived value, not a raw mask.

## Block-I/O repeat flags

On every iteration of `INIR`/`OTIR`/`INDR`/`OTDR` that still has work to do
(B ≠ 0 after the decrement) the Z80 re-derives:

| Flag | From |
|---|---|
| X/Y | the rewound PC's high byte (the LDIR/CPIR rule) |
| H | B's low nibble, when carry is set |
| P/V | the parity of B±1 (or B) xored against the incoming P/V |
| WZ | PC + 1 |

- [D] MAME `block_io_interrupted_flags()` (`z80.cpp:580-604 @ mame0289`, invoked
  by the macros in `z80.lst:769-880 @ mame0289`), **except `WZ = PC + 1`**: [D]
  Visual Z80 (a transistor-level simulation of a die netlist, via
  hoglet67/Z80Decoder#2, not a measurement) is the evidence for it. MAME added
  it in `580447173e` (2023-12-03) and lost it again in `0c42667cf0`
  (2024-06-03); POM2 keeps it (AMONT FAUX, audit `parite-queue-storage-bus-cpu`).
- Trap: MAME's `pv_val` is a LAZY field whose getter re-parities the stored byte,
  so the flag that lands is the *inverse* of the `(pv_old ^ pv())` it stores: P/V
  ends up SET when the two agree.
- **zexdoc/zexall are blind to this**: they run under CP/M and never execute an
  I/O block instruction, and stay 100 % green with the non-repeating INI/OUTI
  formula, which is wrong on ~99.5 % of the vectors of the four repeating opcodes. Pinned by `z80_block_io_flags`.
- [A by report] P. Helcmanovsky's Z80 Block Flags Test v5.0, which prints the
  same values on a Mostek MK3880 (screen on the redcode/Z80 wiki), run on this
  core on 2026-12-25 with the Spectrum's three ROM calls stubbed: all 60 F values
  (LDIR, CPIR, OTIR, INIR and their descending forms at four addresses) and its
  390 records of H against B match. His Z80 INT Skip v5.0 agrees too: no
  interrupt inside DD, FD, EI or DI runs, P/V cleared when one is taken after
  `LD A,I` / `LD A,R`.

## Tests (all link `Z80.cpp` only)

| Test | Covers |
|---|---|
| `z80_core` | committed smoke: spot assertions on every opcode page, T-state totals, IM1/IM2/NMI/EI shadow |
| `z80_block_io_flags` | 16 Tom Harte vectors inline (carry set/clear × data bit 7 × both H nibble edges), and the rows and rules of the Block Flags Test, for every B |
| `z80_q_flags` | 21 of z80test's rows (P. Rak, MIT) in "full" and "ccf" variants, the walk rewritten natively, CRCs from a real Spectrum |
| `z80_zexdoc`, `z80_zexall` | Frank Cringle's exercisers (CRCs captured on real Zilog silicon), 67 + 67 blocks OK. SHA-256-pinned configure-time downloads from anotherlin/z80emu; ~46.7 G T-states each (~50 s native, label `slow`) |

- zexdoc alone is NOT a sufficient gate: it masks X/Y (zexall's CRCs catch the
  `BIT n,r` X/Y rule).
- With all 160 z80test rows, "memptr" (BIT n,(HL) after each) and "ccf" match
  everywhere, "full" everywhere but EXX (the original keeps its CRC in the
  alternate set, not comparable) and the four rows of NEC and ST parts.

**[SingleStepTests/z80](https://github.com/SingleStepTests/z80) sweep** (1 000
vectors per opcode, [D]): 1 092 files / 1 092 000 vectors (base + CB + ED + DD +
FD + DD CB + FD CB) checking A F B C D E H L, all four shadow pairs, IX IY SP PC
WZ, I R IM IFF1 IFF2, every listed RAM cell and the T-state count: 100 % but for
`37`/`3f` and their DD/FD forms, which were swept before the Q rule and score
1000/1000 with it (37, 3f, dd 37, fd 3f, run again 2026-12-30 with 159 other
files: state, RAM and T-states all match, the bus traces too but for the order
of a push's two writes, since corrected). The corpus is ~1.4 GB and publishes
only *defined* opcodes (undefined ED slots 404), so it is neither vendored nor
gated, and the sweep's harness is not in the tree.
