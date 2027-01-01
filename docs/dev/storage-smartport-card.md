# SmartPort card (//e Liron class)

How does POM2's block-level SmartPort card number its drives, answer each register and call, and lay out its ROM?

Files: `src/SmartPortCard.{h,cpp}`, `src/SmartPortUnit.{h,cpp}`, `src/SmartPort35Unit.{h,cpp}`, `src/SmartPortHdvUnit.{h,cpp}`, `src/LironCommand.h`, `src/SmartPort_ImGui.{h,cpp}`

Slot-plugged Apple UniDisk 3.5 interface card (the "Liron") for ][ / ][+ / //e,
default slot 5, and the built-in slot 5 of the
[//c-class profiles](storage-smartport-iic.md). **Block-level, no IWM** (the same
synthetic-block divergence as the [HDV card](storage-hdv-card.md)); the card that
runs the real firmware is `LironCard`.

[B] Apple II UniDisk 3.5 Owner's Manual (1984) p. 3: "For installation on an Apple
IIe or an Apple II Plus, you need the UniDisk 3.5 interface card … The interface
card supports a maximum of two UniDisk 3.5 drives"; any Apple II with 64 KB. The
Apple part number of the Liron board is not established here.

It is not the 1991 Apple II 3.5 Disk Controller Card (the SuperDrive card), whose
block service this class gives in SuperDrive mode (catalog `superdrive`, //e only;
[B] its Owner's Guide, pp. v and 2: IIGS or IIe, SuperDrive / Apple 3.5 Drive /
UniDisk 3.5, "up to two disk drives to a card").

## The chain is the cable's

[B] Apple IIc Technical Reference, SmartPort; [C] the Liron's INIT scan at
`$CDED`: the host numbers the drives ON THE CABLE 1, 2, 3… in cable order, and the
numbers hold until the next bus reset.

- A bay set to "(empty)" is no drive: it is not on the cable, and the drives
  behind it take the next numbers. There is no hole. A drive with no disk **is**
  on the cable and answers offline.
- `numberedLength()` / `numberedBay()` (the guest's paths) latch the numbering at
  the guest's first access after a power cycle, a boot entry, an INIT call or a
  unit-count change; a warm RESET keeps it. The numbers never move under a
  transaction.
- `chainLength()` / `bayForChainNumber()` are the host's questions and number
  nothing.
- A drive plugged later stays unnumbered until the next of those events. One
  unplugged since answers `$28` at its old number. On the //c bus
  (`SmartPortBusUnit::present` false) a UniDisk gives no ACK and the host firmware
  retries, rescans and returns `$06` BUSERR when no drive is left ([C] UniDisk ROM
  `$EA46-$EA69`, Liron `$CA76`/`$CDED`/`$CD5C`); a synthetic HDV answers BADUNIT
  `$11` ([F] POM2's).
- STATUS unit 0, the ProDOS decode (`$43` → chain position), the `$C0n0` select,
  the SmartPort dispatch and the //c bus binding all go through it.
- The CFFA3000 is not a chain: its eight devices are fixed slots
  (`compactsChain()` false).

Pinned by `smartport_unit_visibility`.

## Unit count

`unitCount()`: an even count from 2 to 14 (`kMaxUnits`), default 8
(`kDefaultUnits`), set by `setUnitCount`, persisted as `smartport_slotN_units`.
After A2retroNET, the A2Pico firmware that presents up to eight 32 MB volumes as
one controller. It is what the card **answers for**: STATUS unit 0's device count,
the unit range of the `$CE00` engine, `bayCount()` for the media rows, and the
legacy registers (`$C0n0` maps the chain position to its bay; past the chain = no
device), so no bay outside `bayCount()` is reachable.

- Units 0/1 are ProDOS's drive 1/2 of the slot. Units 2+ exist for the guest only
  through the SmartPort STATUS enumeration, which ProDOS 8 2.4+ performs on a
  `$Cn07 = $00` card and remaps onto empty slots: with eight units in slot 5,
  ProDOS 2.4 lists S5 D1/D2, S2 D1/D2, S4 D1/D2, S1 D1/D2. A `$01` block device is
  never enumerated past drive 2.
- Snapshot per-unit records: v1/v2 two, v3 eight, v4 fourteen, v5 adds the chain
  numbering (`kChainTail`). An older blob's records load and the other bays are
  reset.

Pinned by `smartport_eight_units` (boots A2DeskTop's 800K image off unit 0 with
seven synthesised volumes behind it and reads DEVLST off the main bank as the boot
runs: eight devices at 8, two at 2) and `smartport_unit_visibility` (raising the
count to 4 makes bay 3 reachable).

**The SuperDrive card has two units.** `setUnitCount` clamps to 2 in SuperDrive
mode, so every NEW configuration gets two: the factory (`SlotCardFactory`), the
settings restore (a saved count above 2) and the panel, whose combo offers 2 alone.

- A restored SESSION keeps the count it was saved with, as the Liron's does: its
  guest numbered that chain. Hence `SessionMachine` and `SessionIIc` set the count
  BEFORE the mode (the mode does not touch the count).
- Nothing saved is dropped: a disk in a bay past the count stays mounted,
  unreachable, with its `smartport_slotN_unitK_*` keys and the saved `_units`
  untouched. `setUnit` logs it once per mount ("the guest cannot reach it. Move it
  to a bay below 2"); the SmartPort panel and Internal Disks & Media list it as
  "Not reachable on this card".
- Eject All and a rebuild's list of diverted copies walk it too: `bayLimit()`, not
  `bayCount()`.

Pinned by `storage_coordinator` (`testSuperDriveTwoUnitsKeepsKeys`),
`storage_bay_settings`, `storage_deferred_diversion`.

## Device-select protocol (`$C0nX`)

| Reg | Access | Meaning |
|---|---|---|
| `$C0n0` | write | unit select (chain position → bay; past the chain = no device) |
| `$C0n1` / `$C0n2` | write | block low / high byte |
| `$C0n1` / `$C0n2` | read | the handler's buffer pointer low / high |
| `$C0n3` | read | next byte (auto-increment, 512 B) |
| `$C0n3` | write | next byte INTO the current block (write-back-gated) |
| `$C0n4` | read | status: bit 7 = no disk, bit 6 = WP, bit 0 = latched I/O error |
| `$C0n5` / `$C0n6` | read | STATUS block count low / high (the ROM driver reads them with LDX / LDY) |
| `$C0n7` | write | SmartPort-call parameter push (cmd, then 10 param-list bytes) |
| `$C0n7` | read | no-medium answer: 0, `$2F` (no disk) or `$28` (no device) |
| `$C0n8` | read | start index of the handler's first page |
| `$C0n9` | read | SmartPort result stream (STATUS payloads, READ data) |
| `$C0nB` / `$C0nC` | read | result count low / high |
| `$C0nD` | read | WRITE push-page count (2 → 512 bytes expected on `$C0n3`; 3 for WRITE `$09`) |
| `$C0nE` | write / read | SmartPort BEGIN / EXECUTE (returns the error code) |
| `$C0nF` | read | post-stream error re-poll (`$27` after a failed WRITE commit) |

`streamOffset_` is per unit and wraps every 512 B; unit select latches
`activeUnit_` and resets it.

**`$C0nF` reports this call's outcome and nothing else.** The card has two front
doors on the same units. The ProDOS driver latches failures in the legacy
`ioError_[unit]`, which only a `$C0n0/1/2` write clears; the `$CE00` handler writes
none of those and ends with `LDA $C0nF` on *every* path. So the re-poll is gated on
`spPushPages_`, non-zero only in the WRITE branch (the one that arms a stream, and
which clears `ioError_` for its own unit first): a failed ProDOS read cannot poison
a later SmartPort call. Pinned by `smartport_call_error_isolation` (real 6502
through the firmware).

## SmartPort calls (`$Cn0D`)

`JSR $Cn0D / DFB cmd / DW paramList`: error in A + carry, return address bumped 3.
A 174-byte 6502 handler at **`$CE00`** in the card's `$C800` bank (`buildC800`)
saves ZP `$42-$45`, collects the command and the first 10 param-list bytes through
`$C0n7`, EXECUTEs through `$C0nE`, then moves data (`$C0n9` pull / `$C0n3` push).

| Command | Behaviour |
|---|---|
| STATUS `$00` | unit 0: controller status, bit 6 of byte 1 set ("no interrupt", TN SmartPort #2). Per unit: general status + 24-bit block count. Code `$03`: 25-byte DIB. Code `$05` on a 3.5" unit: the UniDisk's 8-byte status (`$00` × 7 then `$FF` at idle) |
| READ `$01`, WRITE `$02` | 512-byte blocks; WRITE uses the legacy commit machinery, so errors latch |
| FORMAT `$03` | no-op success; keeps the image's blocks, where a real UniDisk writes zeros ([C] ROM `$E3B9-$E3C7`): POM2's policy |
| CONTROL `$04` | code 0 reset; code 4 EJECT takes a 3.5" disk out through the UI thread, an HDV stays |
| INIT `$05` | renumbers the chain |
| READ `$08`, WRITE `$09` | the UniDisk's 524-byte Macintosh blocks (below); other units answer `$01` |
| `$40-$45` | `$01` (the Liron dump's `$CC5B` `CPX #$0A`) |

`$C0` is the Apple 3.5 Drive (IIgs, IWM in the host), not this card.

**DIB**: a UniDisk 3.5 is "DISK 3.5", type `$01`, subtype `$00` (UniDisk 3.5 #5);
an HDV is "POM2 HARDDISK", type `$02`, subtype `$20` (not-removable, no extended
bit).

**524-byte blocks** ([B] UniDisk TN #4; [C] ROM `$E96E` / `$E987`): 12 tag bytes,
then the 512, whatever byte count the caller gives. **A block image has no room for
the tags**: they read 0, and those a program writes are lost, with one line in the
log. WRITE `$09` pushes 12 + 256 + 256 bytes: the handler's first page starts at
index 244 of a pointer 244 lower, so nothing past the 524 is read.

| Error | When |
|---|---|
| `$01` | bad command |
| `$04` BADPCNT | wrong parameter count (below) |
| `$11` | unit 0 on any call but STATUS/CONTROL/INIT |
| `$1F` | CONTROL codes 0/1 to unit 0 (the controller's interrupts; this card has none) |
| `$21` | bad status/control code |
| `$27` / `$28` | I/O / no device |
| `$2B` / `$2D` / `$2F` | write-protected / bad block / offline |

- **The parameter count is checked twice**: on a unit-0 call by the controller (the
  Liron's `$CDE3` table, `kLironParameterCounts` in `LironCommand.h`), on a call to
  a UniDisk by the drive ([C] its ROM's table `$E892`, `kUniDiskParameterCounts`:
  INIT 2, READ `$08` / WRITE `$09` 4). `$04` comes before `$11` or any other answer
  of the drive. HDV units and SuperDrive mode do not check it ([F]).
- A UniDisk tests a WRITE's protection before its block range ([C] ROM
  `$E8B2-$E8BA`), an HDV unit the other way round.
- General status bits 2 and 3: both models here (this card and `LironCard`'s
  responder) use 1 = protected / 1 = format allowed, as the IIgs Firmware Reference. The Apple IIc Technical Reference and [B] UniDisk 3.5
  Technical Note #3 print "0 =", but [C] the drive's own ROM answers `$E8` / `$F8` /
  `$FC` (offline / online / protected, `$EDA3-$EDBB`): 1 = protected.

**The oracle is the real firmware.** `smartport_liron_parity` puts the same calls
to this card and to `LironCard` (the Liron EPROM over the bus to
`SmartPortBusDevice`) and compares A, the carry and the returned bytes. Only the
HOST side is real there: what the firmware decides on its own (unit 0, command
range, chain length, the count on unit 0) is ground truth. What the drive answers
comes from POM2's responder, so agreement proves nothing about a UniDisk; those
answers are held to the drive's own ROM (`kDriveAnswers` in the test, from runs of
its dispatcher) and to the Apple IIc Technical Reference's Protocol Converter
chapter ("UniDisk 3.5" notes; Brutal Deluxe's `iwm_protocolconverter.pdf`). One
divergence is kept and pinned: the controller's interrupt byte (`$40` here, `$00`
from the Liron).

## Slot ROM and `$C800` bank

`buildRom`, 256 B with the slot baked in:

| Address | Content |
|---|---|
| `$Cn00` | `JMP $Cn20` (boot vector) |
| `$Cn01/03/05` | `$20/$00/$03` |
| `$Cn07` | `$00` (SmartPort); `$01` on a //c (ProDOS block device). **Not `$3C`**, the Disk II marker |
| `$Cn0A` | `JMP $Cn50` (fixed driver entry, below) |
| `$Cn0D` / `$Cn10` | `BIT $CFFF` / `JMP $CE00` (SmartPort entry) |
| `$Cn20-` | boot: load block 0 of drive 1 to `$0800` |
| `$Cn50` | `BIT $CFFF / JMP $CF20` (ProDOS driver entry) |
| `$Cn6F` / `$CnA2` | READ / WRITE |
| `$CnE0-$CnE2` | spare |
| `$CnFB` | `$00` |
| `$CnFC-$CnFD` | `$00 $00`: ask STATUS, as the real Liron page |
| `$CnFE` | `$1F`: format + read + write + status, 2 units |
| `$CnFF` | `$0A` (a SmartPort call goes to `$CnFF`+3 = `$Cn0D`); `$50` on a //c |

| `$C800` bank | Content |
|---|---|
| `$CD00` | WRITE pre-flight: `$2F` for a drive with no disk, `$28` for no device, from `$C0n7` |
| `$CD10` | STATUS |
| `$CD30` | [boot-failure scan test](storage-hdv-card.md#hdv--smartport-synthetic-firmware-boot-failure) |
| `$CD60` | FORMAT + bad command |
| `$CD80` | unit latch |
| `$CE00` | SmartPort handler |
| `$CF20` | ProDOS dispatch: PHP / SEI / CLD, unit latch, command, then PLP / `CMP #1` (C = A != 0) |

**Trap: `BIT $CFFF` before the jump into `$C800`**, as the real Liron does. On a
//e with SLOTC3ROM off (the default) any read in `$C300-$C3FF` latches the MMU's
INTC8ROM flip-flop, and `$C800-$CFFF` then answers from the *internal* ROM
(`Memory::memRead`, MAME `apple2e.cpp:c300_int_r`). The 80-column firmware reads
`$C3xx` constantly, so a bare `JMP $CE00` runs motherboard bytes as the handler.
`$CFFF` clears INTC8ROM and releases the expansion owner; fetching the `JMP` at
`$Cn10` re-claims the window for this slot (`SlotBus::slotRomRead` latches the owner
on any access to the slot page). Pinned by `liron_smartport_dispatch` (the whole
matrix through a real 6502, synthetic AND real-ROM identity passes).

**Unit decode (`$CD80`)** is the Liron's own ([C] `roms/liron.rom` `$CC1E`): bay =
D + 2 × (bit 6 of `$43` ≠ bit 2 of the card's slot number), so ProDOS's slot-2
mirror of units 3-4 reaches them. Bit 7 alone would list one image twice.

**WRITE** pre-flights the medium, then probes `$C0n4` bit 6 and returns `$2B`
without touching memory if protected. **STATUS** tests only the medium (`$2F` /
`$28`); a locked bay still returns the block count, so ON_LINE names it.

**Interrupts are masked, as on the Liron** ([C] `roms/liron.rom` `$CBFF` PHP / SEI,
`$CBE6` CLD), around both entries: no IRQ between the unit latch and the last byte
streamed through `$C0n3`. The caller's I and D come back with the PLP, and the
carry is recomputed from A after it. The dispatch sits at `$CF20` because that is
the one run of the real Liron bank that holds no code (`$CF1C-$CFDA`, `$FF` fill;
`static_assert`ed): the slot page has no room and `$CD00-$CD9F` neighbour the
Liron's own code. Pinned by `smartport_rom_layout` § 6 (stepped: I set at every step
of the stream).

**`$Cn0A` is a fixed entry on real hardware.** Software that bypasses `$CnFF`
hardcodes `JSR $Cn0A` with the same `$42-$47` ZP parameters: French Touch **DIX**
(`boot_unidisk.a`: `modread JSR $C50A`) streams its menu and demos into
Language-Card RAM this way. Pinned by `smartport_unidisk_entry`.

**Real Liron ROM (`roms/liron.rom`, optional).** The BMOW/Yellowstone dump, 4 KB:
per-slot `$Cn00` page at `slot×256`, `$C800` bank at 2048. On a machine with slots
`loadLironRom` re-bases the slot page on it (identity `$Cn07=$00`, `$CnFB=$00`,
`$CnFE=$BF`, `$CnFF=$0A`) and overlays the HLE entries (`$Cn00` boot, `$Cn0A`→
`$Cn50`, the `$Cn0D-$Cn12` stub, `$Cn20-$CnE2`): the real IWM/UniDisk code cannot
run without the drive-side 65C02. The overlay stops at `$Cn12`, so the dump's own
`$Cn13-$Cn1F` survive.

- **Never loaded on //c-class** (plug-site gate on `noPhysicalSlots`): the on-board
  `$C500` stub keeps `$Cn07=$01` so the //c boot scan never SmartPort-enumerates it.
- Without the dump a machine with slots gets the same class on POM2's own page
  (`setSmartPortClass`, the factory and the SDK). OzDOS reads those bytes and stops
  at its title without them; ProDOS makes the call.

## Units, write-protect, boot

- Each `SmartPortUnit` owns its bytes; `SmartPortHdvUnit` wraps `Block512Backing`.
  Settings: `smartport_slotN_unitK_{type,path,writeback}`. The card implements
  `MountableMediaCard` over its `unitCount()` units.
- **One write-protect rule per card** ([R1](../archive/todo-2026-10-05.md), settled
  2026-09-07; code comments say "TODO.md R1"): a unit is write-protected when its medium is
  **or** when write-back is off (`SmartPortUnit.h`; `SmartPort35Unit` through
  `Disk35Image`, `SmartPortHdvUnit`, whose `writeBlock` refuses, and `DiskImage` for
  the Disk II). The HDV-class *cards* (`ProDOSHardDiskCard`, `CffaCard`) stay
  writable in session whatever the write-back flag: a different card, a different
  rule. Pinned by `smartport_mixed_units_smoke` (both units, both toggle states,
  same answer) and `media_contract` (the three leaves, both SmartPort wrappers, the
  Disk II / HDV cards; `Block512Backing::isWriteProtected` is the documented
  non-fold).
- **Boot**: a library click (or CLI insert + boot) routes 3.5"/HDV to the primary
  `SmartPortCard` and `controller->bootFromSlot(card->getSlot())` on every profile
  that has one, //c-class included.

Also pinned by `smartport_card_smoke`.

## SmartPortCard: a unit that left the chain

Source: src/SmartPortCard.cpp (`SmartPortCard::spExecute`, the check after the count check)

A SmartPort call names a unit number inside the count, but that drive has left
the chain since INIT numbered it (its bay was emptied: Slot Config's "empty"
type, `setBayType(bay, "")`).

**What the real firmware does.** [C] `roms/liron.rom`, run by
`smartport_liron_parity` (the "unit that left the chain" cases): nobody
acknowledges the command packet. `$CA8A` sends it 3000 times (`$0BB8` at
`$CA8A-$CABB`, about 5.2 M cycles), `$CA7D` then re-runs the INIT scan
(`$CDED`: bus reset, new count in `$07F8+n`) and sends the packet 3000 times
more. `$CDED` leaves `$5A`, the packet's destination, at the NEW COUNT, so the
retry goes to the last drive still on the chain: that drive serves the call, a
READ returns ITS block and a WRITE writes ITS disk, with A = `$00` and the carry
clear. With no drive left the retry fails too and the call returns `$06` BUSERR
(`$CD5C`), the count now 0. [C] The //c ROM's bank 1 (32 KB rev 0) has the same
routines, relocated: count check `$CE3F`, retry `$CB00`, scan `$CF90`, `$06` at
`$CECC`.

**What POM2 does.** It takes the firmware's answer where it is an error code (no
drive left: `$06`, and the chain counts 0 from here on, as the scan left it) and
NOT its redirection, which would hand a caller another disk's blocks or write
its block on another disk. With drives left the answer is `$28`: [B] Apple IIGS
Firmware Reference (1987) Table 7-6 p. 156 (page image read), "$28 NODRIVE The
device is not connected. This error can occur if the device is not connected but
its controller is." It is also what the firmware answers that number on the next
call, once its scan has dropped it below the count. The chain keeps its numbers
(the firmware's scan renumbers the drives behind the one that left): a resident
ProDOS must not reach another drive under a number it has mapped (`onReset`).

Not modelled: the ~5-8 s the firmware spends retrying.

Only a CABLE chain (`compactsChain`; SuperDrive mode too, its firmware [F])
gives `$06`. The CFFA3000's empty fixed slot is `$28`, its count kept: [F],
settled by its AVR firmware.
