# Microsoft Premium SoftCard //e (auxiliary slot)

How the auxiliary-slot Z80 card shares the aux RAM with the 6502, and what of it was inferred from software.

Files: `src/PremiumSoftCard.h`, `src/PremiumSoftCard.cpp`, `src/DebugAddress.h` · Z80 core: [cpu-z80.md](cpu-z80.md)

The extended 80-column card's 64 KB and 80 columns, with a 6 MHz Z80B on that
same RAM. Not a slot card, so not in the catalog: setting `premium_softcard`
(Devices ▸ Z80 / CP/M cards).

- Seated on SlotBus **slot 0**, which a //e does not have (Memory decodes
  $C080-$C08F itself), so the card gets the bus's pacing, reset, rewind (`SLOT0`)
  and CPU-clock fan-out. Trap: those walks must include slot 0, not only 1-7.
- It holds the one aux slot, so no RamWorks beside it: `Memory::setAuxSlotPort`
  drops the geometry to one bank and `$C071/3/5/7` swap nothing.

**Evidence.** No emulator had it and no schematic is online. The Programmer's
Manual (archive.org `microsoft-premium-softcard-iie-programmers-manual`) describes
the software interface, not the registers. Everything below is read off
Microsoft's CP/M 2.25 and 2.26 (6502 and Z80 BIOS) and the Installation manual
pp. 72-74.

## Registers and memory

- The Z80's memory is the aux RAM by physical address (`Memory::auxPhysical`:
  $C000-$CFFF the aux LC bank 1, $D000 bank 2, $E000 the rest), **except
  $0400-$07FF**: two AM9114 SRAMs on the board hold the text page the 6502 and the
  video see, and the Z80's own $0400-$07FF is DRAM under it (`dram0400_`). Trap:
  sharing that page lets every character on screen overwrite GBASIC's code
  (`6 * 7 = 6`).
- The Z80 calls the 6502 with `CALL $0040` → `LD I,$80`: the card sees I on A8-A15
  in the refresh cycle and holds the Z80. The 6502 polls the status byte (RAMRD
  read of aux $2000 = the Z80's I; $FF is the console fast path), serves the 7-byte
  mailbox at $45-$4B, and releases with $41.
- `$C07E` (`Memory::AuxSlotPort::c07eWrite`): bit 0 Z80 out of reset, bit 2 the
  6502's aux accesses have A15 inverted, bit 6 run. A power cycle clears it;
  Ctrl-Reset does not ([B] the auxiliary slot has no RESET line; [F] the real
  board), and CP/M cold-starts through its 6502 code.

## Debugger and hot path

- A flipped access is named `aux0a15` (`aux0a15lc1/lc2` at `$D000-$DFFF`):
  `Memory::debugBank`'s `AuxA15`, which `pom2::physicalCell` (`DebugAddress.h`)
  turns into the cell it reaches. Breakpoints, BPMR / BPMW, their conditions and
  gates are kept under that cell, and a watchpoint on an aux cell also diverts the
  CPU address the flip reaches it from (`pom2::a15Alias`,
  `EmulationController::syncDebugHook`): `aux0:$4123` stops a flipped access at
  `$D123` (bank 1), `aux0lc1:$D123` does not.
- `auxDivert_` folds into `iieFastRead_`, `auxFlip_` into `iieWriteSlow_`
  (memWrite's //e gate): a //e without the card runs the same instructions.

## Not established

- That the status answers only while bit 6 is set: nothing in the software forces
  it, and the boot works without that gate.
- The 6 MHz: the manual's "three times as fast" and [A] a 12 MHz oscillator on the
  board (photo, apple2.org.za), halved: inferred.
- RAM contention between the Z80, the 6502 and the video is not modelled.

Test: `premium_softcard`: both CP/M versions boot, `DIR`, GBASIC computes `6 * 7`;
negative controls for the text-page SRAM.
