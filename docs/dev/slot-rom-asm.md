# Hand-written slot ROMs (`SlotRomAsm`)

How to write or change a slot page POM2 supplies itself, without typing an address.

Files: `src/SlotRomAsm.h`, `src/PascalPrinterRom.h`, `src/DiskIIBootRom.h`, `src/DiskIIBootRom13.h`

| Used by | When |
|---|---|
| `SmartPortCard`, `ProDOSHardDiskCard`, `FujiNetCard`, `PrinterCard` | always: they have no dump |
| `SuperSerialCard`, `GrapplerCard`, `ClockCard` (ThunderClock), `Ccs7710Card`, `Dan2Card`, the Disk II's boot PROMs (`DiskIIBootRom.h` 16-sector, `DiskIIBootRom13.h` 13-sector) | the fallback when their dump is not in `roms/` |

`PascalPrinterRom.h` holds the Pascal entry points `PrinterCard` and `GrapplerCard` share.

**An address is never typed. It is a label, and the assembler computes the byte.** Hand-counted pages fail in three
ways: a region outgrows its budget and overwrites its neighbour (a write routine eating the ProDOS STATUS, which
then answers `$27` on a healthy bay); a region *shrinks* and leaves a displacement pointing past the routine it
names, which no hexdump flags; or a displacement is mistyped.

```cpp
pom2::SlotRomAsm a(rom_, slot_, "ProDOSHardDiskCard");

a.region("entry", 0x00, 0x08)
 .jmp("boot")                       // $Cn01 = $20 falls out of the operand
 .poke(0x03, 0x00);                 // platform-mandated signature byte

a.region("driver", 0x50, 0x66)
 .emit({ 0xA5, 0x42, 0xC9, 0x01 })
 .branch(0xF0, "read")              // displacement resolved in finish()
 .label("dispStatus").jmp("status");

a.region("tail", 0xFE, pom2::kSlotRomBytes)
 .emit({ 0x03 }).byteOf("driver");  // ProDOS driver entry offset

romLayoutError_ = !a.finish();
```

| Call | Emits |
|---|---|
| `region(name, start, limit)` | nothing; opens a bounded span and defines `name` at its start |
| `label(name)` | nothing |
| `emit({…})` | raw bytes, bounded |
| `branch(op, label)` | opcode + displacement |
| `jmp/jsr(label)` | opcode + lo + `$Cn` |
| `byteOf(label)` | one byte = the label's offset |
| `poke(offset, v)` | one byte at a mandated address, inside the open region |

`finish()` resolves every reference and returns false on: a region over budget, **two regions claiming the same
bytes**, a branch outside the −128..+127 window, a reference to an undefined label, a duplicate label, a poke outside
the open region, or a byte emitted with no region open. The first error is kept, with a message that names the
region; cards publish it as `romLayoutError()` and every card's smoke test asserts it is clear. `slot_rom_asm` tests
the assembler itself, because a card test would also pass with a `finish()` of `return true`.

**Not `constexpr`, on purpose**: every absolute reference carries `$Cn`, and the slot comes from settings at runtime,
so there is no constant to fold. The check runs when the page is built, once at card construction.

**The listing.** `POM2_DUMP_SLOT_ROM=1` makes every card print its page as it is built, diffable against the last
build. The occupancy column shows a routine approaching its budget before it crosses:

```
; ProDOSHardDiskCard — page $C500 (illustrative: the 2026-08 layout; today's
; driver sits at $58, read $6E, write $9C, status $D0 — POM2_DUMP_SLOT_ROM=1)

driver  $050..$066  22 of 22 bytes
    $062  dispStatus:
    $050  A5 42 C9 01 F0 10 C9 02
    $058  F0 33 C9 00 F0 04 A9 01
    $060  38 60 4C C0 C5 EA

write  $08D..$0C0  43 of 51 bytes
```
