# Memory: bus, ROM loading, IIe paging, //c profile, power-on RAM

How `Memory` is split, which ROM dump shapes load, how a //c is detected, how
IIe paging is routed, and what RAM holds at power-on.

Files: `src/Memory.{h,cpp}`, `src/MemoryProfile.h`, `src/MemoryProfile_IIcClass.{h,cpp}`, `src/MemoryWatch.cpp`, `src/MemoryVideoLog.cpp`, `src/MemoryLanguageCard.cpp`, `src/MemoryGamePort.cpp`, `src/MemorySnapshot*.cpp`, `src/MemoryCpuView.cpp`, `src/MemoryBeamView.cpp`, `src/PaddleInputs.h`

See also: [memory map](../machine-reference.md#memory-map),
[soft switches](memory-soft-switches.md), [floating bus](memory-floating-bus.md),
[RamWorks III](memory-ramworks.md), [keyboard and paste](memory-keyboard.md),
[reset and boot](memory-reset-boot.md).

## Where each concern lives

`Memory` is the bus, the paging and the RAM. Split out, one concern per file:

| File | Owns |
|---|---|
| `Keyboard.{h,cpp}` | Keyboard latch and host paste FIFO → [keyboard](memory-keyboard.md) |
| `PaddleInputs.h` | Game port: paddles, buttons, Open/Solid-Apple + Shift, the `$C070` RC-discharge latch |
| `MemoryWatch.cpp` | The debugger's read/write watchpoint bookkeeping; the hot-path halves stay in `Memory` (docs/dev/debugger-overview.md § Debugger: architecture, the CPU hook, where a stop happens) |
| `MemoryProfile_IIcClass` | Every //c-class quirk (below) |
| `MemoryVideoLog`, `MemoryPaste`, `MemoryLanguageCard`, `MemoryGamePort`, `MemorySnapshot*`, `MemoryCpuView`, `MemoryBeamView` | What the name says |

Game port: the `$C061-$C067` read path calls `paddles_.button0/1/2()` and
`paddles_.discharging(idx, stockSincePaddleStrobe(idx))`. The snapshot
serialises each axis's trigger (`latchCycle(i)`), armed count
(`armedCount(i)`) and beam time (`strobeVideo(i)`).

Pinned: `input_io_smoke`, `paste_smoke`, `ui_worker_contention`.

## Access-cycle stamps

- `Memory::accessCycle()` = `cycleCounter` + the in-flight instruction's
  elapsed cycles.
- `Memory::videoAccessCycle()` = the same on the beam's clock. It is the stamp
  `pushVideoEventLocked` uses; a card that keeps its own cycle-stamped log of
  the same accesses (the Chat Mauve latch ring) must use it too.

## `loadAppleIIRom` dump shapes

| Size | Content | Handling |
|---|---|---|
| 12 KB | `$D000-$FFFF` (][+ Autostart + Applesoft) | Any stack of 2 KB chips up to 16 KB loads ending at `$FFFF` |
| 16 KB | `$C000-$FFFF` | Direct (MAME/AppleWin) |
| 20 KB | II+ system pack | The loader skips 4 KB of filler. Pinned `system_profile_smoke::test20kIIPlusRomLoad` |
| 32 KB | //e "system+video" | Firmware at offsets `0x4000-0x7FFF`; lower half = video/charset (`loadCharRom`). `pickLower16KFor32K=false` |
| 32 KB | //c, //c+ | TWO 16 KB banks: bank 0 (lower) = cold-reset entry, bank 1 (upper) = alt firmware via `$C028` ROMBANK, stashed in `IIcClassProfile::altFirmware_`. `pickLower16KFor32K=true` |

Both halves of a 32 KB dump carry valid-looking reset vectors: the profile is
the source of truth, not the contents.

## //c-class detection

[B] Apple's identification table distinguishes IIc firmware from original and
enhanced IIe firmware at `$FBC0` once `$FBB3 = $06` is established
([Apple II Miscellaneous Technical Note #7](https://prodos8.com/docs/technote/misc/07/)).
POM2 takes the family from the loader's `iieMode` flag and checks `$FBC0`.

[C] Bank 0 of the local images:

| ROM | `$FBB3` | `$FBC0` | `$FBBF` |
|---|---|---|---|
| 16 KB IIc | `06` | `00` | `FF` |
| IIc ROM 0 | `06` | `00` | `00` |
| IIc Plus | `06` | `00` | `05` |

- `payload[0x3BC0]==0x00` → //c-class: `Memory::iicProfile_` is set, INTCXROM
  is forced on every reset, there are no physical slots. Fires for the 16 KB
  rev-255 AND the 32 KB rev-0/3/4/X //c+ dumps.
- then `payload[0x3BBF]==0x05` → //c+ (`IIcClassProfile::isPlus_`; gates the
  on-board IWM + MIG). A plain //c uses `A2BUS_DISKIING` at slot 6 (MAME
  `apple2c()` `apple2e.cpp:5247-5300` @ mame0289 — the ROM 255 machine only;
  the 32 KB `apple2c0`/`c3`/`c4` swap in `A2BUS_IWM`, `:5333-5355`).
- `IIcClassProfile::hasAltBank_` is narrower: true only on 32 KB dumps that
  provide an alt-firmware bank. The 16 KB rev-255 //c has `isIIcClass=true`
  but `hasAltBank_=false`.

## MemoryProfile (//c-class strategy)

`Memory::iicProfile_` is **null on II/II+/IIe**: one `if (iicProfile_)` branch
on the hot path, zero virtual calls.

The profile owns the alt firmware (16 KB), the ROMBANK flag, the //c+ flag, the
IWM/SmartPort hub pointers and the 2 KB MIG gate array (`migRead`/`migWrite`).
The MIG is ported from [D] MAME `apple2e.cpp:617-723` @ `mame0289` **except**
the drive selects: [C] the //c+ ROM (`$E603`/`$E503`/`$E4F2`) writes `$CE40` to
select the external 3.5" and `$CE60` to release it (`$F54C` for the 5.25"), the
reverse of MAME's `mig_w`. POM2 follows the ROM; with MAME's order the firmware
finds no Sony on the rear port.

Delegated by the dispatcher:

| Call | Range |
|---|---|
| `forcesIntCxRom`, `onResetSoftSwitches` | reset |
| `romBankToggle` | `$C028` |
| `ioReadIWM` / `ioWriteIWM` | `$C0E0-$C0EF` |
| `internalRomRead` / `internalRomWrite` | `$C100-$CFFF` under INTCXROM, incl. //c+ MIG `$CC00/$CE00` + alt-firmware bank 1 |
| `languageCardRomRead` | `$D000-$FFFF` alt firmware |

`Memory::setIWM` / `setSmartPortHub` / `setIWMAuthoritative` are façades. What
stays in `Memory`: `ioudis` (shared with the //e), `intC8Rom`, LC, paging and
the generic soft switches.

Pinned: `iic_boot_trace_smoke`, `iic_nodisk_boot_trace_smoke`,
`system_profile_smoke`, `iwm_device_smoke`. `iicplus_boot_trace` is a probe
(`make probes`).

## IIe paging

`setIIEMode(true)` MUST be called BEFORE `loadAppleIIRom`: the loader's split
depends on the flag. It adds aux 64 KB, the 4 KB `internalIORom` for
`$C100-$CFFF` and the aux LC bank trio. All IIe paths are gated behind
`iieMode`. The `$C000-$C00F` switches update the `iieMemMode` bitmask:

| Switch | Routes |
|---|---|
| ALTZP | `$0000-$01FF` |
| RAMRD / RAMWRT | `$0200-$BFFF` |
| 80STORE + PAGE2 | swaps `$0400-$07FF`, and `$2000-$3FFF` when HIRES |

Pinned: `iie_memory_smoke`.

### INTC8ROM latches on reads AND writes

INTC8ROM is clocked by the address decode, not by R/W (UTAIIe 5-28). A
`$C3xx` **write** under INTCXROM latches it too: `memWriteSlow`'s INTCXROM
branch handles `$C3xx` before returning, as the read path does in every
INTCXROM state. The `$C100-$CFFF` window has no read/write asymmetry
(INTC8ROM and the `$C800` owner compared over every INTCXROM × SLOTC3ROM
state). Pinned `iie_c8xx_smoke`.

## Power-on RAM pattern

`Memory::clearRam()` fills user RAM + LC + aux + RamWorks with `00 FF 00 FF …`
at power-on, profile switch and cold boot only; soft and hard resets preserve
RAM. **It is a deterministic stand-in, not a measurement:**

- [D] MAME `apple2.cpp:296-297` @ `mame0289` fills this way since commit
  `b24ab572` (2019-02-17), "AppleWin-like memory fill; fixes hang in Joust":
  chosen to make a game start. AppleWin's own default is `FF FF 00 00`.
- [B] Sather, *Understanding the Apple II* p. 4-18 (page image): "at power up,
  much of RAM goes to a state of all zeroes" — a tendency, not a map.
- [A] Reports from real machines disagree: a //c (ROM 4) holds `00` over
  `$xx00-$xx7F` and `FF` over `$xx80-$xxFF`; a Platinum //e `FF` on even pages,
  `00` on odd; two enhanced //e's two more patterns (N. Westgate's survey for
  AppleWin issue #206); one //e close to this fill. It depends on the DRAM
  maker and the board.
- [F] Any one machine's true pattern. Settled by: a RAM dump taken before the
  cold start runs, per machine.

What the fill is for: software that needs RAM non-uniform (Joust, Jigsaw and
Pooyan read `$4D-$4F`) and repeatable runs.

Trap: a fingerprint of a whole HGR page depends on the fill, since what a
program leaves unwritten in the screen holes is still there. *Troll Sports
Math* leaves 40 bytes, and Casso (`FF FF 00 00`) published another hash of the
same picture (`troll_sports_math` pins both). Hash the visible bytes to compare
emulators.

## Text/HGR row interleave

Woz's DRAM-refresh trick:

- text: `addr = base + 0x80*(y%8) + 0x28*(y/8)`
- HGR: `addr = base + 0x400*(y%8) + 0x80*((y/8)%8) + 0x28*(y/64)`

## Test/debug write helpers

There is no raw mutable pointer into `Memory`: a stray poke through one would
silently clobber ROM. Use:

- `writeRamUnchecked(addr, val)` for targeted RAM pokes: `assert(addr <
  0xC000)`, bypasses IIe paging, writes the main bank.
- `loadFlatTestImage(src, len)` for Klaus 64 KB bulk loads: asserts
  `testMode == true`.
