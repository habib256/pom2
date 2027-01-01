# //c-class on-board SmartPort (3.5" and HDV boot)

Which firmware serves slot 5 on each //c ROM, and when may POM2's stub be visible at `$C500`?

Files: `src/SmartPortCard.{h,cpp}`, `src/Memory.cpp` (`memRead`), `src/MemoryProfile_IIcClass.{h,cpp}`, `src/IIcExternalSmartPort.{h,cpp}`, `src/MainWindow_Media.cpp`

`project_iic_smartport_boot` in code comments and backlog pages is the working
name of this subject; it refers to this page, there is no tracker behind it.

## Three paths, by ROM

| Machine | Slot 5 is served by |
|---|---|
| 32 KB //c (rev 0/3/4) | the machine's own firmware |
| //c+ | the machine's own firmware and shared IWM |
| 16 KB //c (rev 255) | POM2's host-served stub |

- **32 KB //c.** Its bank-0 `$C500` page is the disk controller firmware (the
  Liron's routines, relocated: `$C88C` in bank 1 is the Liron's `$C806` with its
  addresses moved), and it talks to the rear-port drive as an intelligent SmartPort
  device over the disk port. `IIcExternalSmartPort` answers that bus for the units
  of the built-in slot-5 card: see
  [the external port](storage-iic-external-port.md). Nothing is punched over `$C500` while a unit holds media
  (`IIcClassProfile::servesExternalSmartPort`): the firmware enumerates the drive,
  ProDOS lists `S5,D1/D2` next to the internal `S6`, and `bootFromSlot(5)` jumps
  into the real page and boots through it. Pinned by `iic_external_smartport`.
- **//c+.** Its ROM probes the external SmartPort bus at reset, HDV units included.
  The Sony mechanisms keep their IWM/MIG path; external SmartPort devices use the
  protocol responder. `bootFromSlot(5)` takes the reset path rather than jumping
  into `$C500`, which does not discover the rear device when entered outside the
  ROM's boot scan.
- **16 KB //c.** The dump has no 3.5" firmware at all. The **same `SmartPortCard`**
  as on the //e is built into slot 5 and its `$Cn00` page is punched through the
  forced INTCXROM. Faithful IWM/Sony is not used there because the real //c-class
  masks all slot ROM (a normal card's `$Cn00` is invisible) and MAME models no
  3.5"/SmartPort on the plain //c.

## The stub path

- **ROM hole** (`Memory::memRead`, //c-class INTCXROM branch): `$C500-$C5FF` (bank
  0) returns `slots.slotRomRead(addr)` **iff** `iicSmartPortArmed_`, the machine is
  not serving the external bus through its own firmware, AND
  `slots.peripheral(5)->exposesIicOnboardRom()` (a unit holds media). Bank 1 is
  handled earlier by `internalRomRead`, so the hole is bank-0 only, which preserves
  the //c+ alt firmware's `$C500` data.
- **Trap: the "armed" gate** (`Memory::setIicSmartPortArmed`). The stub MUST NOT be
  visible during the //c ROM's own autostart: a real rev 0/3/4 keeps its SmartPort
  firmware at `$C500`, and a booted ProDOS calls `$C5xx` entries the stub does not
  provide. Substituting it corrupts a multi-device boot (Disk II in slot 6 + media
  in the on-board SmartPort) into a garbled "Apple //c" banner. So `bootFromSlot`
  **arms** (explicit GUI/CLI boot only) and every `coldBoot/softReset/hardReset`
  **disarms**: a normal reboot always sees the real `$C500` firmware. Trade-off:
  persisted SmartPort media does not auto-reboot; boot it from the Library or Slot
  Config "Boot".
- **Device select** (`$C0D0-$C0DF` = slot 5) is never masked: the stub's
  `$C0D0-$C0D4` protocol already reaches the bus.
- **Identity**: `$Cn07` = `$01` (ProDOS non-removable block device), NOT `$3C`: the
  Disk II marker makes the //c treat slot 5 as a second Disk II. ProDOS STATUS (cmd
  `$00`, routine at `$CD10` in the `$C800` bank) returns the block count in X/Y
  through `$C0n5/$C0n6`, so ProDOS ONLINE / BITSY size it correctly. The rest of
  the page: [SmartPort card](storage-smartport-card.md#slot-rom-and-c800-bank).

## Routing and tests

`MainWindow::routeMount35` uses SmartPort on all profiles. `routeMountHdv` +
`ensureHdvCardForBoot` send a //c-class HDV to the slot-5 SmartPort
(`SmartPortHdvUnit`), **never** to a cffa/hdv slot card (masked, unbootable). The
//c and //c+ profiles have a `smartport35` built-in at slot 5.

Pinned by `iic_onboard_smartport_smoke` (armed ROM-hole gating + block I/O through
`Memory`). `test_iic_dual_boot_trace` is a headless diagnostic for the garbled
banner (`--target probes`, not a ctest).
