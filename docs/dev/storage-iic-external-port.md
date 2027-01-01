# The //c and //c+ external 3.5" port (`IIcExternalSmartPort`)

How a 3.5" or hard-disk unit reaches the //c firmware through the rear connector, which
machine supports what, and how to tell a Sony drive from a UniDisk.

Files: `src/IIcExternalSmartPort.{h,cpp}`, `src/SmartPortBusPort.h`,
`src/MemoryProfile_IIcClass.cpp`, `src/SlotConnectors.h`, `src/SmartPort_ImGui.cpp`,
`src/mediapanel/MediaPanel_ImGui.cpp`. Protocol:
[storage-smartport-bus.md](storage-smartport-bus.md).

## Sony or intelligent UniDisk

Apple 3.5 (Sony) is an IWM mechanism; UniDisk 3.5 is an intelligent SmartPort device. A Floppy
Emu implements either depending on its selected mode, and its SmartPort HD mode is intelligent
too ([BMOW manual](https://www.bigmessowires.com/femu-instructions.pdf)). The UI and mount
routes keep these identities distinct. The //c+'s Sony drives:
[storage-sony35-drive.md](storage-sony35-drive.md#the-c-and-its-drives).

## The units

They come from whatever sits in slot 5 through `SlotPeripheral::smartPortBusUnit` (the built-in
`smartport35` the //c profiles plug there): what the user mounts on "slot 5" is what the
firmware finds on the port. Up to fourteen (`SmartPortBusDevice::kMaxUnits`), so the card's
`unitCount()` reaches the firmware whole. With six units (two 3.5", four HDV) the 32 KB //c
ROM's INIT scan numbers all six and ProDOS 8 2.4.3, booted from the internal 5.25", lists S5, S2
and S4 D1/D2 next to S6 and /RAM; at eight, the card's default, S1 D1/D2 join them, eleven
ProDOS devices in all. Pinned by `iic_smartport_six_units` (eight, six, and two at 2).

`SmartPortBusPort.h` is the MACHINE↔DEVICES contract; `EmulationController` owns the port and
hands it to `Memory`, which forwards it to each //c-class profile it builds.

## The plain 32 KB //c

One IWM drives the internal 5.25" and the rear connector; the enable line picks the drive. POM2
keeps the 5.25" on `DiskIICard` (its LSS is the write authority everywhere; a second controller
on those soft switches sends DOS 3.3 into seek storms, and `iic_diskii_no_iwm_conflict` pins that
the machine's shared IWM stays out of it). So the external port carries its **own** `IWMDevice`,
used only as a register tracker (Q6/Q7, enable, SEL, the phases) with no mechanism attached, and
a `SmartPortBusDevice` that answers the bytes.

`IIcClassProfile::ioReadIWM / ioWriteIWM` route `$C0E0-$C0EF` to it. It tracks every access and
**claims** one only while a unit holds media (`live()`), and the firmware is addressing the bus
(PH1 + LSTRB high and PH2 low, the port enabled, drive 2, the rear connector, selected) or a
transaction is in flight. Everything else falls through to the Disk II. A claimed access must
reach the Disk II in no form:

- not as a read side effect: on the real machine the internal drive is not enabled during that
  traffic, and forwarding it leaves the card's empty second bay spinning for ever;
- not as a `$C0Ex` write on the slot bus (`ioWriteIWM` returns the claim): the packet bytes are
  the exact shape of a Disk II write sequence and the card splices them as flux.

## The //c+

Same connector, its own SmartPort implementation (bank 1, trampolined through page 3): the bus
send at `$C896` with the Liron's sync table (`$C88F-$C894`), the presence scan at `$F215-$F237`:
drive 1 enabled (`$C0EA` at `$F220`), motor on (`$C0E9` at `$F223`), fifty polls of SENSE. The
rear 3.5" chain sits behind drive 1, devsel 1 + the MIG's 3.5" select.

The shared IWM already owns the port for the MIG-routed Sony drives, so the port tracks no
registers of its own: `ioReadIWM / ioWriteIWM` perform the access on that IWM and call the
contract's `shared*` hooks around it (`sharedWantsWrite` → `setBusCapture`, `sharedAfterWrite`,
`sharedAfterRead`), with the same claim rule but for the drive-2 test.

When its firmware serves the port, `EmulationController::bootFromSlot(5)` is a reset
(`Memory::iicPlusBootsSlot5ByReset`): the real `$C500` entered directly never scans the port, the
reset-time scan at `$F223` does.

Pinned in `iic_external_smartport` (D: empty bay boots the external 3.5"; E: internal boot lists
both units).

## Snapshots

The port is a self-identifying tail of the //c-class profile's blob: `XSP2` (its private IWM
behind a length, the bus state, the phase byte and a four-byte media mask); `XSP1`, with a
one-byte mask, still loads. The state must travel: the rewind ring snapshots every frame and a
block transfer spans several, so a port started clean on restore hands the firmware an empty
reply. A blob without the tail still restores and starts the port clean.

## The 16 KB //c (ROM 255)

It has no SmartPort firmware: its `$C500` is not a disk page (`FF 20 4D CE …`), so nothing on
that machine can speak to an intelligent drive (the reason for the ROM 0 upgrade). Its rear
connector takes a second 5.25", `DiskIICard` drive 2. A 3.5" there is reachable only through the
host-served `$C500` substitute, a POM2 extension: **a real ROM 255 //c cannot reach a UniDisk
3.5; POM2 serves its own boot page.**

- [C] `apple2c-16K.rom` (SHA-1 `1a9b8aca5e32bb702ddb7791daddd60a89655729`): `$FBBF = $FF`,
  `$C503 = $CE` (no block-device signature); both 32 KB dumps POM2 probes read `$FBBF = $00`
  (ROM 0) and carry the SmartPort signature at `$C501-$C507`. [B] Apple II Technical Notes,
  UniDisk 3.5 #2: "the UniDisk 3.5 IIc ROMs and later".
- The interface says so, as dim text, only on such a machine with a unit holding media (not on a
  32 KB //c, a //c Plus or a slotted machine): "A real ROM 255 //c cannot reach a UniDisk 3.5
  (Apple added it in ROM 0). POM2 serves its own boot page here." It is in the SmartPort panel
  under "Card: slot %d" (`SmartPort_ImGui.cpp`, from the panel snapshot's `iicRom255`, read under
  the lock the snapshot already takes) and in Internal Disks & Media under the slot-5 heading.
  Both read `Memory::isIIcRom255()` (`MemoryProfile::hasAltRomBank`, false on a 16 KB ROM).
- The substitute is armed only by an explicit slot-5 boot and disarmed by every reset, because
  ROM 255's `$C5` page belongs to its mouse: [C] `$C59B` and `$C5AC` are the decimal conversion
  behind the mouse's INPUT, called from `$C7B6`, `$C7C1` and `$C7D2`.
- PR#7 never reaches `$C5` (`$C700`: `LDY #$01`, `LDX #$60`, `BRA $C6FB` → `JMP $C60B`, the
  `$C6` page's boot with drive 2 selected) and boots drive 2 with the substitute armed: pinned by
  `iic_onboard_smartport_smoke` (ProDOS 2.4.3 in drive 2, drive 1 empty).

## What Apple supports on the rear port

The Slot Config "Disk port" row says it (`SlotConnectors.h`):

| Machine | Supported | Source |
|---|---|---|
| //c (ROM 0 and later) | "a maximum of two UniDisk 3.5 drives, or one UniDisk 3.5 and a Disk IIc"; the Disk IIc (no pass-through) plugs into the back of the UniDisk | [B] UniDisk 3.5 Owner's Manual (1984) pp. 3, 8, Fig. 10 |
| //c Plus | at most three external drives: Apple 3.5 Drives first, then UniDisk 3.5s, then up to two 5.25"; internal 3.5" = S5D1, external 3.5" = S5D2, S2D1, S2D2; **both** 5.25" are external, S6D1 and S6D2; the first external 3.5" boots at power-on or reset when the internal bay is empty, "not … when a PR#5 is entered" | [B] [Apple TIL 03435](https://www.savagetaylor.com/TIL/TIL03435.pdf) (1988) |
| any chain | 0-2 Apple 3.5 Drives first, 0-2 UniDisk 3.5 before any 5.25"; the IIc external drive and the DuoDisk last (no daisy-chain port); a Disk II cannot be chained (no DB-19) | [B] Apple 3.5 Drive Owner's Guide (1986) App. A (written for the IIGS) |

POM2 keeps that ORDER (Sony drives before the intelligent units on the //c Plus,
`EmulationController::connectExternalSony35`; a 5.25" is never on the bus, so it is last by
construction) but does not bound the COUNTS: the slot-5 card's units (8 by default, up to 14), two
external Sony drives and two 5.25" on a //c Plus, and both 3.5" units and drive 2 on a //c. Those
totals are the owner's decision. Apple's three-external-floppy limit is distinct from logical HD
units supplied by an intelligent emulator. A Liron's empty bays do not count
([card-liron.md](card-liron.md#an-empty-bay-is-no-drive)).
