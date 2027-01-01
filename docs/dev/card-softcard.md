# Microsoft SoftCard (Z80, CP/M)

How the SoftCard takes the Apple's bus, translates addresses, keeps time, and boots CP/M.

Files: `src/SoftCardZ80.h`, `src/SoftCardZ80.cpp`; arbitration in `src/SlotBus.h`, `src/EmulationController.h` · Z80 core: [cpu-z80.md](cpu-z80.md)

Catalog key `softcard`, no ROM to probe (the hardware has none: the CP/M boot
disk finds the card by toggling slot windows). [D] Ported from MAME
`src/devices/bus/a2bus/a2softcard.cpp` @ mame0289 (f34f0250) (R. Belmont, 176
lines; line references in the source).

## Hardware facts

- **The toggle is a `$CnXX` WRITE** (MAME `write_cnxx`, :86-107), not a DEVSEL
  access; reads of `$CnXX` float. The grant releases the Z80's WAIT line and
  raises slot DMA; the release re-asserts WAIT, so the Z80 **freezes in place and
  resumes exactly there**. Only the *first* grant after a bus reset resets the
  Z80 to PC=$0000 (`m_FirstZ80Boot`). The Z80 releases the bus by writing its own
  `$CnXX` through the $E000 window (6502 $Cn00 = Z80 $En00).
- **Six address windows** (dma_r/dma_w, :109-176 @ mame0289), NOT a +$1000 wrap:

| Z80 | 6502 |
|---|---|
| $0000-$AFFF | $1000-$BFFF |
| $B000-$BFFF | $D000 (Language Card) |
| $C000-$CFFF | $E000 |
| $D000-$DFFF | $F000 |
| $E000-$EFFF | $C000 (I/O) |
| $F000-$FFFF | $0000 (zero page) |

  CP/M gets RAM at Z80 $0000 and its BIOS sits on the Language Card. All accesses
  go through `Memory::memRead/memWrite`, the real bus, so soft-switch side
  effects and LC/aux paging are the same for both CPUs. `IN` and `OUT` go the
  same way: [B] on the rev E schematic /IORQ and /MREQ are not wired.
- **One Z80 access can be two Apple cycles.** [B] Manual p. 2-30 and the rev E
  schematic: every odd T-state holds one phase 2, the address buffers are on all
  the time outside the refresh, and R/W is a flip-flop that /WR clears. So a
  memory cycle of 3 T that starts odd, and every IN and OUT, reach the address
  twice: `LD A,(0E030H)` moves the speaker once or twice depending on the
  T-states before it. A store that starts odd is a read, then the write one cycle
  later. The grant always restarts the Z80 on an odd T-state (WAIT goes up with
  phase 2). Derived from the drawing, not measured. `SoftCardZ80::hold` /
  `endHold` replay it for `$C000-$CFFF` only.
- **Z80 clock = 2× the Apple bus clock** ([B] manual p. 2-30, 2.041 MHz, as
  quoted in `SoftCardZ80.h`; [D] MAME :42), not the 6502's under an accelerator.
  `dmaRun` converts 2 T-states → 1 bus cycle, then to CPU cycles at the
  accelerator's ratio (odd-T and fractional carries kept across slices), and
  feeds `Memory::advanceCycles` per Z80 instruction: **emuCycles never leaves the
  6502 domain**, and the video event log, Disk II LSS and audio pacing are
  CPU-agnostic.
- The Apple IRQ line reaches the Z80 only through switch S1-4, off in the
  standard position ([B] rev E schematic, manual p. 2-34); POM2, like MAME,
  models it off.

## Bus arbitration (generic, any DMA card)

- `SlotPeripheral::dmaActive()/dmaRun()` + `SlotBus::dmaClaimant()` (lowest slot
  wins), mirroring MAME's a2bus DMA chain, consumed by
  `EmulationController::runCpuSlice`: the single point both `workerLoop` and
  `tickFrame` route their 4096-cycle chunks through.
- Hand-over is instruction-precise both ways: the granting `STA $CnXX` calls
  `M6502::stop()`, so the in-flight `run()` chunk ends at that boundary (`run`
  re-arms `running` on the next call), and `runCpuSlice` gives the rest of the
  chunk to the other CPU.
- Single-step (`Mode::Step`) calls `stepBusMaster`: one Z80 instruction while the
  card owns the bus, otherwise one 6502 instruction. The debugger's disassembly,
  breakpoints and profiling are 6502-centric; stepping the Z80 adds nothing to
  the 6502 history.

## Snapshot

The Z80 register file + enabled/firstBoot/T-carry go into the card's `SLOTn`
blob (magic `SFZ2`, hand-packed little-endian, foreign blobs ignored). The rewind
ring captures slots, so bus ownership round-trips through rewind; **file
snapshots do not** (`includeSlots=false` by design). `restoreMachineState`
therefore force-disarms any live DMA claimant first, or a stale Z80 would execute
over the restored RAM. A file snapshot *saved* mid-CP/M does not resume the
session (the parked-6502 continuation runs without the Z80's results): inherent
to slot-less snapshots, as for the excluded disk state.

## Looks like a bug, is the hardware

Checked against UTAIIe pp. 5-28/5-29 and [D] MAME `apple2e.cpp` `write_slot_rom`
@ mame0289, which calls `write_cnxx` whatever INTCXROM says.

1. On IIe-class profiles a Z80 write through the $E000 window to $C007
   (SETINTCXROM) wedges the machine until RESET: INTCXROM masks $CnXX writes, so
   the Z80's own release toggle cannot reach the card. The real IIe MMU inhibits
   I/O SELECT' the same way; MAME delivering it is *its* view-banking
   simplification, not oracle behaviour.
2. Any $CnXX write toggles the bus, AI `/mem` pokes sweeping the card's slot page
   included (the endpoint is deliberately bus-faithful). Recover with `/reset`.

Sysgens that look like emulation bugs and are not:

- The 56K/60K sysgens print through the **IIe 80-col firmware**, which stores
  even display columns in AUX $0400: a main-RAM-only screen scrape misses every
  other character ("Sfcr PM").
- On a II+ those same sysgens write $00s: wrong machine class, they need the IIe
  console, and MAME behaves identically. The 44K master is the II+ image.
- 56K/60K CBIOS lives in the Z80's $B000-$DFFF windows = 6502 $D000-$FFFF
  Language Card RAM: the boot exercises the LC heavily.

## Tests

| Test | Pins |
|---|---|
| `softcard_toggle` | window edges, write toggles / read does not, first boot vs resume, the Apple cycles of each kind of Z80 access, execution from translated RAM + zero-page write, snapshot round-trip, a full `tickFrame` 6502→Z80→6502 through `runCpuSlice` |
| `softcard_cpm_boot` | II+ 40-col, to a live `A>` in ~11 M cycles: `disks_5.4/dsk/cpm22.dsk`, the "Softcard 16-sector disk (Microsoft 1980)" 44K v2.20 master (Asimov `images/cpm/os/`) |
| `softcard_cpm_boot_iie` | //e + IIe paging, same target: `disks_5.4/dsk/cpm60k.dsk`, 60K v2.23. Banner byte-identical to [D] MAME `apple2ee -sl4 softcard` |

The two boots skip when the disk or a ROM (`apple2p.rom` / `apple2e.rom`, `disk2.rom`) is absent.
