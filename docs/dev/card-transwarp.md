# TransWarp (Applied Engineering)

How the 3.58 MHz accelerator card changes the 6502's speed, which accesses it slows, and what its ROM shadow does.

Files: `src/TranswarpCard.h`, `src/TranswarpCard.cpp`, `src/SlotPeripheral.h`, `src/SlotBus.cpp`, `src/Memory.cpp`, `src/EmulationController.cpp`

Catalog `transwarp`, for the II / II+ / //e. Port of MAME `bus/a2bus/transwarp.cpp` (R. Belmont). Full
notes in `src/TranswarpCard.h`. An accelerator speeds the 6502 only; peripherals keep their own time
(docs/dev/clock-threading.md § Clock, worker thread and clock sources, the host-pacing law).

## Structure: a multiplier, not a second CPU

- MAME puts a second `W65C02` on the card and has it DMA the Apple's bus for every access, because a MAME
  a2bus card cannot retime the host CPU. In POM2 the worker's per-frame budget IS the CPU clock, so the card
  publishes a multiplier (`SlotPeripheral::cpuSpeedMultiplier`, aggregated by `SlotBus`) and the machine keeps
  its own `M6502`. Closer to the board (same program, faster clock), and free on the hot path.
- **Not the same memory.** [B] the AE TransWarp User's Manual v1.1 (pp. 2, 7, page images) and Apple Assembly
  Line 6:6 (March 1986, txbobsc.com/aal/1986/aal8603.html; "AAL" below) give the card 256 KB of its own RAM
  holding a copy of the ROM and standing in for main and, by AAL alone, the first two aux banks. POM2 keeps one
  memory and charges what that arrangement costs (§ The 1 MHz cycles).
- **No detection register**: no slot ROM, no `$C0nX` window; MAME's header says there is no way to detect it
  besides timing vblanks. Everything is `$C072` / `$C074`, snooped off the bus: `SlotPeripheral::snoopsBus()` /
  `busSnoop()`, cached by SlotBus as one pointer, so the snoop sites (`Memory::softSwitchAccess` for `$C07x`,
  the four `SlotBus` window dispatchers) cost a null test on any ordinary machine.
- `$C074` is the one address the card takes OFF the bus (MAME's `dma_w` returns there, so it never reaches the
  paddle latch); `$C072` is watched and passed through. That asymmetry is in the MAME source and is kept.

## Speed

Full = 7.159/2 = 3.579545 MHz, half = 7.159/4, from the 7M line: 3.5 and 1.75 of its cycles in one of the
Apple's. The refresh of its RAM takes one Apple cycle in 16: [B] AAL 6:6 counts 53 of the card's cycles in 16,
**3.3125×** (`kFullSpeed`), and [A] measured "about 3.3" at best. POM2 runs that as an average. [F] Half speed,
by the same count, is 27/16.

## When the speed is read (any accelerator)

- Both frame loops (`EmulationController::workerLoop` and `tickFrame`) budget the frame in BASE cycles and
  re-read `Memory::cpuSpeedMultiplier()` (a fast slot card's multiplier, else the CPU-socket accelerator's)
  under the lock at the start of every CPU slice (`chunkMultiplierLocked`).
- `chunk = min(ceil(remainingBase × m), the cycles to the next multiple of 4096 of the cycle counter, the cycles
  to the end of a socket chip's slow-down window)` (`chunkCyclesLocked`); `doneBase += ran / m`. A slow window
  that opens mid-frame slows the rest of that frame.
- Every change of speed ends the slice at the instruction that makes it (`Memory::requestSliceEnd`).
- `scaledFrameBudget()` is for callers that want the frame's nominal size.
- **The device-clock fan-out runs at the same granularity**: both loops hand the sampled multiplier to
  `applyAcceleratorClock(mul)`, so every emuCycles consumer (speaker and cassette queues, both floppy-sound
  voices, every card's replay cursor) converts its stamps with the clock that was live (RWTS polling `$C0EC`
  opens one slow window per disk read). One `double` compare per chunk, nothing on a machine without an
  accelerator.
- The beam's clock keeps the part of a cycle left over at each change (`vAnchorFrac_`), and the paddles count on
  it while the card holds the CPU, so a timer that ran out stays out when the window closes.

Pinned by `transwarp_chunk_sampling` and `accelerator_clock_chunk` (after a frame, `emulatedCpuClockHz() ==
1 022 727 × cpuSpeedMultiplier()`).

## The 1 MHz cycles

- [B] AAL 6:6: an access to `$C000-$CFFF` and a write to `$400-$BFF` / `$2000-$5FFF` ("written through" to the
  motherboard's RAM) each take one cycle at 1 MHz. `TranswarpCard::slowBusCycle` gives that in the card's
  cycles. What is left over is kept and saved: blob version 3, **always the same size, or the rewind ring grows
  eightfold**.
- `Memory::noteSlowBusCycle` lengthens the instruction under way, so the beam, every device and the frame budget
  see it, the opcode fetch of code that runs from a slot's ROM included.
- The card waits for the Apple's next cycle and takes it whole: no text says so, but with that wait the eight
  SpeedTest loops timed on a real card ([A by report] ReActiveMicro's table, in `TranswarpCard.h`) come within
  3 % (text 1.76x for a real 1.72x; 2.33x without it).
- The RAM fast path is untouched: the card closes it over the two screen areas the way the video write log does
  (`setScreenWriteThrough`, `writable[]` cleared), and over the //e's internal ROM with one of the tests
  `memRead` already made (`internalRomFast_`).
- The //e's internal ROM costs its cycles but opens no slot window: [D] MAME's `dma_r` sees it, for 20 µs; with
  the board's half second, 40-column output would never leave 1 MHz on a //e set as the manual's Fig. 2 draws it
  ([F] the board's decoder).
- Nothing is charged at 1 MHz, to a card that has let go, to a DMA card's processor, or to the host where it says
  so (`setUnattributedAccess`: debugger, Paint, SDK); a FujiNet block is bounded at about 40 cycles.
- Not modelled: RamWorks banks past the second, where AAL (1 MHz) and the manual p. 7 (fast) disagree.

## Slow-down windows

They open and close on an instruction boundary.

| Access | Length | Evidence |
|---|---|---|
| `$C090-$C0FF` and `$C100-$C7FF` | half a second from the last access (`kSlotSlowMicros`) | [B] AAL 6:6; [A] the 150 kΩ and 10 µF beside the board's 74LS123, 0.42 to 0.50 s by the [B] data sheets; [C] the card's own self-test needs ~50 ms. MAME's 20 µs is a guess |
| `$C070` | a whole PREAD | [D] MAME's length |

The Disk II's platter, sequencer and 556 count bus-clock time (`setMachineCpuClock` against `setStandardClock`,
STORAGE-015), so the drive turns at its real rate and the fast 6502 meets it that much more often. The
slowdowns are modelled because they are what the board does; which disk code depends on them (a cycle-counted
write loop, say) is not pinned by a test.

## Only a power-up activates the card

`onReset` leaves it as it is (halted after `$C074 = 3`, its shadow released after `$C072`); `onPowerCycle` and a
fresh plug run the power-up: enable, shadow, full speed.

- [B] Manual v1.1 p. 6: "The only way to activate TransWarp is by powering-up, or "cold-booting", the computer";
  p. 7: after 3 the card is off "until the TransWarp is again activated by cold-booting the system"; AAL 6:6:
  "you have to turn the computer off and back on again with the power switch".
- [C] The v1.4 firmware is power-up only: it overwrites $1000-$1FFF and the language card and zeroes `$03F4`.
- [D] Not followed: MAME's `reset_from_bus` (`transwarp.cpp:214-234 @ mame0289`) re-enables on any reset, which
  would re-run the firmware and cold-start the Apple at every Ctrl-Reset.

Pinned by `transwarp_card` (Ctrl-Reset after the ][+ boot keeps `$1000-$1FFF`).

## ROM shadow

- **Dump**: `roms/ae_transwarp_1.4.bin` (4096 B, CRC32 `afe37f55`, MAME `ROM_START(warprom)`); in the ROM
  catalogue, downloaded like every firmware, not tracked in the repository. Without it the card accelerates and
  never shadows.
- **What it is**: the card's **boot firmware**, not a patched Monitor. W65C02 code with every vector at `$F000`
  that tests RAM, copies itself to `$1000`, writes `$C072` to drop the overlay, reads and checks the Apple ROM
  (`$F800` = `4A 08 20`) through the language-card switches, points the IRQ vector (`$FFFE`) at `$FFE0` and
  boots through the Apple's reset vector, or prints `READ ROM` / `BANK SWITCH` / `RAM MEMORY` / `SLOT TIMEOUT
  ERR`.
- A v1.3 dump exists (CRC32 `66e25df5`, not in MAME): the same program $218 bytes shorter, with a 9-byte RAM
  test, a 16-byte copy check, a `$DE $ED` signature test at `$FFF8` instead of the `$F800` one, and a single
  `ERROR =` message.
- **Swap**: a straight 4 KB swap in the ROM mirror (`Memory::loadRomBytes`), free at run time, with the displaced
  Apple bytes kept in `displaced_` for the swap back.
- **Probing**: `TranswarpCard::loadRomFromDisk` probes `findFirstResource` over both spellings `RomCatalog`
  advertises, so the card and the ROM Status panel resolve the same file (per-user data dir, installed bundle).
  The catalogue also carries the ThunderClock name `ClockCard` prefers (`Thunderware_REV_1.3_ROM_U9.bin`).
  Pinned in `transwarp_card` (panel and card must agree) and `rom_fetch`.
- **Trap, `setRom` while the shadow is up**: `engageShadow()` early-returns on `shadowing_`, so `setRom` swaps the
  new image into `$F000-$FFFF` itself, and deliberately does NOT re-capture `displaced_`: that holds the Apple's
  own F8 ROM, and re-capturing would hand the outgoing TransWarp image back on `$C072`.
- **Trap, restore**: `Memory::restoreMainRam` skips every byte `writable[]` calls ROM, so `$F000-$FFFF` is never
  part of a snapshot or rewind restore and still holds whichever ROM the last engage/release left there. The
  loader reads the recorded `shadowing_` flag (never derives it from `readA2Rom_`) and calls `engageShadow()` /
  `releaseShadow()` on the difference; otherwise the next `engageShadow()` captures the card's own ROM as
  `displaced_`. Pinned in `transwarp_card`.

## The card's CPU is a 65C02 on every machine

- The real card substitutes its own 65C02 until `$C074=3`; on an NMOS core the firmware's `STZ $C072` (`$9C`)
  would never drop the overlay. So `TranswarpCard::applyBusOwnership` calls `M6502::setCmosSubstitute` on plug /
  power-up / reset / snapshot restore and clears it on halt and unplug.
- `getCpuMode()` keeps reporting the machine's own chip (configuration: the snapshot core check and the CPU menu
  use it); `effectiveCpuMode()` is what executes, and the debugger's disassembly follows it.
- The part is a Rockwell R65C02P4 ([A] photo of a v1.4 board, chip dated 8825:
  [apple2.org.za](https://mirrors.apple2.org.za/Apple%20II%20Documentation%20Project/Interface%20Cards/Accelerators/AE%20TransWarp/Photos/)).
  [A] [j3356](https://www.applefritter.com/content/apple-iie-transwarp-problem#comment-87407) reports removing
  the same part from a TransWarp of unspecified revision. [F] Other revisions remain open. POM2 runs
  RMB/SMB/BBR/BBS and treats `$CB`/`$DB` as NOPs. The same photo shows no crystal: the clock comes from the bus.
- Pinned by `transwarp_card` (`testCardCpuIsA65C02`, and a real ][+ ROM booting through the v1.4 firmware in
  ~9.7 M cycles).

## DIP switches

Persist as `transwarp_dsw1` / `transwarp_dsw2`.

- DSW2 bit 5 defaults to 0: **slot 6 at stock speed**, the Disk II ([D] MAME's INPUT_PORTS; [B] the manual's p. 3
  and its sample configuration, Fig. 2 p. 5, recommend 1 MHz for a floppy controller, serial and clock cards;
  [F] the factory setting is not in the manual).
- DSW1 bits 0-6 mark the slots holding a language-card-style memory card ([B] pp. 3-5): the real card needs them
  because it emulates the language card in its own RAM; POM2 ignores them.

`transwarp_card` drives the card through a real `Memory` + `SlotBus`, because the snoop hooks live there.
