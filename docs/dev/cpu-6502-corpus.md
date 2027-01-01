# Tom Harte 65x02 corpus: what passes, what does not, and why

How to run the SingleStepTests sweeps, and which failures are expected.

Files: `tests/tomharte_cpu_test.cpp`, `tests/tomharte_*.manifest`, `tests/fetch_tomharte.sh` · core: [cpu-6502.md](cpu-6502.md)

## Harness

`tomharte_cpu_test <nmos|cmos> <dir>` runs
[SingleStepTests/65x02](https://github.com/SingleStepTests/65x02): 10 000
randomised single-instruction vectors per opcode (hand-rolled JSON scanner, no
vendored library).

- **Compared**: final A/X/Y/SP/PC, RAM, the 6 architectural P flags, and cycle
  count == `len(cycles[])`. B and unused are phantom, caught indirectly through
  stack RAM.
- **Not compared**: the per-access bus order. The core is instruction-stepped
  (`run(1)` = one opcode) and `Memory::memRead/Write` are non-virtual.
- The corpus is [D], generated from an emulator core, not from silicon.
- Trap: `runVector` re-arms the KIL/JAM + STP `halted` latch for every vector.
  Without it one JAM ($02/$12/$22/…) or STP ($DB) freezes the shared CPU for all
  later vectors. The curated manifest has no JAM, so it would not show.

**Gate**: a curated, SHA-256-pinned subset (`tests/tomharte_*.manifest`),
downloaded at configure time (`-DPOM2_FETCH_TOMHARTE`, default ON; the full
corpus is ~1.4 GB per CPU). `tests/fetch_tomharte.sh <variant> <dir> --all`
pulls a full 256-opcode variant.

`tomharte_6502` / `tomharte_65c02` report `Skipped` when the corpus is absent
(exit 77, ctest's `SKIP_RETURN_CODE`): nothing was verified. `decimal_sbc_cmos`
and `cpu_cycle_count` carry their vectors inline and always run.

## Full sweeps

Run 2026-12-20 against SingleStepTests/65x02 @ `2f6980a2`, all 256 opcodes.

| Set | POM2 table | Files passing | The others |
|---|---|---|---|
| `6502/v1` | NMOS | **244 / 256** (2 440 000 vectors), the 66 undocumented opcodes with results included | the 12 JAMs: POM2 halts on them (3 cycles, PC on the opcode); Harte records 11 cycles and PC+1 |
| `wdc65c02/v1` | superset | **253 / 256** (2 530 000) | `5C`, deliberate; `CB`/`DB`, shipped EMPTY upstream (0 bytes): WAI and STP have no vectors in any set |
| `wdc65c02/v1` | `setNcr65C02` | 221 | also the 32 Rockwell bit ops, NOPs there as on the Apple |
| `rockwell65c02/v1` | superset | 253 / 256 | `5C`; `CB`/`DB`, NOPs on a Rockwell part (1 byte 2 cycles; 2 bytes 4 cycles) where the superset runs WDC's WAI/STP |
| `synertek65c02/v1` (the set Apple documents: no bit ops, no WAI/STP) | `setNcr65C02` | 221 / 256 | `5C` and the 34 reserved `x7 xF CB DB`, below |

- **NMOS `8B` (ANE)**: the harness leaves out the vectors that encode the `$EE`
  constant; POM2 uses `$FF`. Fifteen undocumented opcodes, one per family, are
  in the curated manifest.
- **`5C : 0/10000`** in a full CMOS sweep is expected, not a regression: 8 cycles
  is right, [evidence](cpu-6502.md#5c-on-the-65c02-3-bytes-8-cycles).
- **Synertek's reserved opcodes**: that [D] corpus runs them as 2- and 3-byte
  NOPs of 2-4 cycles. POM2 follows [B] Apple's Appendix A and NCR65C02, 1985 NCR
  data book p. 427 (1 byte, 1 cycle). [A] A BBC 65C12 runs all 32 `x7`/`xF` so
  (hoglet67/6502Decoder, `dormann_d65c10`), and so does Sorbus's 65SC02 with
  `$97` and `$FF`: the corpus's lengths are wrong for them. [F] for the NCR
  silicon, and for `$CB`/`$DB`: a `$0F`/`$DB` run on a real //e or //c settles it.
- `FE`/`DE` (INC/DEC abs,X) are 7 cycles and the abs,X shifts 6 (+1 on a page
  crossing) in every vector of the WDC and Rockwell sets; the vectors are [D].
- **Bus order**: a run on 2026-12-30 that compares the bus too, on 51 NMOS files,
  differs only on the undocumented NOPs, whose operand read was added after it.
  On the 65C02 POM2 follows real captures and Sather, not these vectors.
