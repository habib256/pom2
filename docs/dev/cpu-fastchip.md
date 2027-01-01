# FASTChip //e

Registers, speeds and limits of a2heaven's 0.2 to 16.6 MHz 65C02 in the CPU socket.

Files: `src/FastChip.h`, `src/FastChip.cpp`, `src/CpuSocketAccelerator.h`, `src/ProfileSwitch.h`

A second `CpuSocketAccelerator`: it goes where the Zip Chip goes, Memory's `$C0xx` slow path, nothing on the fast
one (docs/dev/cpu-zip-chip.md § Zip Chip). Setting `fast_chip` (Devices ▸ Accelerators, "FASTChip //e"),
start speed `fast_chip_speed` (0-40).

- **One socket**: `EmulationController::setFastChipInstalled` takes the Zip Chip out and `setZipChipInstalled`
  takes the FASTChip out; a hand-edited file that asks for both gets the Zip Chip.
- **The four //e profiles only** (`fastChipFits`, `ProfileSwitch.h`): on a ][, a ][+ or a //c it is not decoded, so
  the item is greyed and the key kept for the next //e.

## Registers

FASTChip IIe User's Guide v0.06 (a2heaven, 2017), pp. 22-25; the full contract is in `FastChip.h`.

- `$C06A` `$6A` ×4 unlocks, `$A6` locks. Any other value while unlocked starts the Guide's "synchronous sequence"
  ([B] p. 22): the stock clock until `$C06B` is written or a RESET ([F], inferred from the Zip manual).
- `$C06B` write enables the registers once unlocked; read bit 7 = present and enabled. The registers answer only
  while enabled; **the speed survives the lock** (4cade's `hw.accel.a` sets it and locks straight away).
- `$C06C` slot speeds (bit n = slot n fast).
- `$C06D` the speed: 0 off, 1-40 the table on p. 23, 9 = 1.00 MHz = the stock clock, so the multiplier is
  MHz / 1.00.
- `$C06E`/`$C06F` the configuration index and data (0 speed, 1 slots, 2 speaker delay, 3 joystick delay; 4-7 kept,
  inert).

**Slow-downs**: a slot set to normal, the speaker (delay ≠ NONE) and the paddles (≠ NONE) drop to 1 MHz. The manual
gives one duration (sound mode FAST, 1 ms, p. 14) and none for the others, so POM2 uses the Zip Chip's (MAME):
52 ms after a slot access, 5 ms after a speaker or paddle one, the later end winning.

**Sessions**: configuration v2 kind byte 2 + the power-on speed ([session format](../session-format.md)); the live
registers ride the machine snapshot.

Pinned by `fast_chip`: the manual's routines run by the 6502; an 8.3 MHz frame runs about 8.3 NTSC frames of 17 030
cycles; the test asserts 8× to 9× `POM2_TIMING_NTSC.cyclesPerFrame`.
