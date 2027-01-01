# RamWorks III

How the aux-bank select decodes, which bank numbers exist per tier, and what an
absent bank does.

Files: `src/Memory.{h,cpp}`, `src/MemorySnapshot.cpp`, `src/ProfileSwitch.cpp`

Modelled on MAME `bus/a2bus/a2eramworks3.cpp`, with the manual's bank
numbering and absent banks. IIe-only. Tiers 1/4/8/16/48/128 banks (8 MB cap).

## Bank select

Writes to `$C071/3/5/7` latch `bank = data & 0x7F`: predicate `(low & 0x09) ==
0x01` over `$C070-$C07F` (MAME `:108-115 @ mame0289`; [B] US patent
4,601,018 FIG. 5A, an earlier design; the RamWorks III manual names `$C073`
only, and its p. 47 routine needs `$C076` ignored). The same accesses still
pulse the paddle one-shot mirror.

## Absent banks

**A bank number that is not installed selects nothing**: it reads `$FF`, and
what is written under it is dropped at the next select. It is not an alias of
an installed bank, and not the previous bank (AppleWin). There is no clamp
(MAME does not clamp either: it always allocates 8 MB).

- [B] RamWorks III User's Manual v1.4.1: each bank number belongs to one block
  of chips (Table 6-1) and "the bank numbers are not necessarily linear".
- [F] That no alias exists: AE's own FindBanks (p. 47: N / ~N at `$00/$01`,
  written from `$7F` down, read going up) counts right either way, and the
  patent's board aliases with 64K chips. `ramworks_smoke` pins the manual's
  order, and the upward one as POM2's own reading.
- [F] What an absent bank reads on the iron.

## Installed bank numbers

Table 6-1's numbers, in `Memory::ramWorksSlotForBank`:

| Tier | Numbers |
|---|---|
| 256K / 512K / 1 MB (256K chips) | `$00..count-1` |
| 3 MB (1 MB board + 2 Meg expander) | `$00-$17, $30-$37, $50-$57, $70-$77`, the manual's "48 valid banks" |
| 8 MB | All 128 numbers, as MAME [D]; no AE configuration |

- Not modelled: a card filled with 64K chips has `$00/$04/$08/$0C`.
- `ramWorksBank()` and the debugger's `aux<n>` are the **backing index**;
  `ramWorksBankNumber()` gives the `$C073` value.
- Snapshots: the bank byte carries the absent state in bit 7. A 3 MB snapshot
  taken before 2026-11-18 (banks numbered `$00-$2F`) still loads; its upper 24
  banks answer to the card's numbers.

## Storage

`ramWorksBacking_` holds one 80 KB slot per bank (`kRamWorksBankStride =
0x10000 + 0x1000 + 0x1000 + 0x2000`). The `aux*` arrays hold the bank the CPU
selected; `ramWorksSwapToBank` copies visible→backing[prev], then
backing[curr]→visible.

The scanner always sees bank 0, through `videoAuxData()`, which
`Apple2Display` re-reads every `render()`.

`setIIEMode(false)` releases the backing. Wired in `pom2::switchProfile`
(`ProfileSwitch.cpp`, called by `MainWindow::applyProfile`) between
`setIIEMode` and `loadAppleIIRom`. What a reset does to the bank:
[reset](memory-reset-boot.md#what-a-reset-clears).

Pinned: `ramworks_smoke`.
