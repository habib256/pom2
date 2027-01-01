# UniDisk 3.5 interface card, the Liron (`LironCard`)

What the real Liron firmware does, how POM2 hosts up to fourteen units on the card, and
how bays map to the units the guest sees.

Files: `src/LironCard.{h,cpp}`, `src/StorageCoordinator_Persist.cpp`. The bus it speaks:
[storage-smartport-bus.md](storage-smartport-bus.md). The controller:
[storage-iwm.md](storage-iwm.md).

## The card

Catalog `liron`: the card as silicon, the real 4 KB EPROM executing, an `IWMDevice`
behind `$C0nX` and an intelligent drive at the other end of the port. `SmartPortCard` is
the same hardware at the other level: it answers ProDOS's block calls from the host,
borrows only the Liron dump's identity bytes, and is the quick choice.

- **It boots over the SmartPort bus and has no dumb-drive fallback.** The scan at `$C800`
  drives PH1 + LSTRB high, asserts SEL and the motor, polls the status register 50× for
  SENSE, and reports ProDOS `$28` on timeout. Only an intelligent device (UniDisk 3.5, own
  65C02) answers; `SmartPortBusDevice` is that device, at the byte level. Liron accepts
  UniDisk / HD units, not an Apple 3.5 or a physical Apple 5.25 drive.
- **The Sony mechanisms under the IWM are a POM2 construct**, on bays 0-1 only (`kDrives`).
  They are bypassed while the responder is live (`busLive()`: enabled and a bay holds
  media). With it off (no menu offers that; a restored session and a test do) or nothing
  mounted, the card is a Liron with an empty port and the firmware says so; it never reads
  a sector from them.
- **No MIG**: the IWM's SEL line is head select, where `SmartPortHub` uses the MIG's
  `$CE40/$CE60` (offsets `$240/$260`). It is also bit 3 of the Sony register address, a
  POM2 convention: liron.sch, traced from a board by a third party, leaves DB-19 pins 16
  (SEL) and 9 (EN2) unconnected and the IWM's /ENBL2 on no net.
- Two rules when wiring any IWM card: the phase lines must reach EVERY drive on the chain,
  not only the selected one (the firmware sets the register address up before enabling a
  drive); and `devsel` must not pick the drive on a Liron, because SEL is head select.

Pinned by `liron_boot35` (ProDOS 8 on the text page, blocks read over the bus) and
`smartport_bus_handshake` (the exchange itself).

## What the firmware is

[C] `roms/liron.rom`, SHA-1 `fa94ecc2aa23f336f7da9e18bc8f4a6cfbb4ea60`, the same bytes as
the apple2.org.za mirror's "Apple 3.5 Floppy Disk Drive Interface Card ROM":

| Read | What it settles |
|---|---|
| Every path traced from `$Cn00`, `$Cn0A`, `$Cn0D`, `$CnFF` and the `$C800` bank is NMOS 6502 code, no 65C02 opcode | the card runs on a ][ and a ][+ (offered there; [B] the UniDisk 3.5 Owner's Manual names the Apple II, II Plus and IIe, 64 KB) |
| No address-field search anywhere: no `CMP #$D5`, `#$96` or `#$AD` (the //c Plus ROM, which drives Sony mechanisms, has them) | it speaks only the SmartPort bus, so a real Liron cannot run the plain Apple 3.5 Drive; [B] Apple 3.5 Drive Owner's Guide (1986) p. vii lists the Apple IIGS and Macintoshes only |
| Its "continue the boot scan" exit is `JMP $FABA` (`$CEA1`), the Autostart ROM's SLOOP; on an original ][ (old Monitor) `$FABA` is XJSR's `JSR PCADJ2` ($FAB9 `CLC` / $FABA `20 54 F9`: [C] 1978 Reference Manual listing and `roms/apple2o.rom`), the STEP/TRACE JSR simulator: no scan there ([F] what the exit then does) | guarded by `$00 = 0` and `$01 = $07F8`, so probably reached only from an Autostart scan. Settled by: a Liron boot with no disk on the Apple ][ profile |

[B] Apple II Technical Notes, UniDisk 3.5 #2: the ][, ][+ and unenhanced //e Autostart ROMs
do not boot a SmartPort device (`$Cn07 = $00`), PR#n does; POM2 runs those ROMs, so it
behaves the same, and its Boot button is a PR#n. #3 calls the card "the UniDisk 3.5
interface for the Apple ][+ and IIe".

## Units: 2 to 14, 3.5" or hard disk

`LironCard::setUnitCount` (same pair rule as `SmartPortCard::setUnitCount`), fourteen out
of the box. A unit holds a 3.5" 800K image (`Disk35Image`) or a ProDOS hard disk up to
32 MiB (`Block512Backing`); both are block devices to this firmware, and `ImageUnit` answers
for whichever is loaded. There is no type selector, the FILE decides: a `.woz`, or anything
that loads as an 800K 3.5", is a 3.5"; anything else (and anything past 1 MiB, unread) is a
hard disk.

- `mountBay` loads the incoming disk first and only then retires the other kind, so a file
  that fails to mount leaves the unit's disk in place. The two-phase mount (`adoptBay`)
  keeps the same order, mounts either kind from the bytes phase 1 read, and declines, for
  the caller's `mountBay`, only what those bytes do not settle (a small image that is no
  3.5").
- Hard disks get the two-phase eject (`prepareEjectBay`) and the background autosave
  (`blockBackings()`, index = bay); 3.5" bays keep their one-phase mount and two-phase
  whole-file flush.

**Why fourteen.** [B] Apple supports **two** UniDisk 3.5 per interface card (UniDisk 3.5
Owner's Manual, 1984, p. 3: "If you plan to connect more than two UniDisk 3.5 drives to an
Apple IIe or an Apple II Plus, you must install another interface card"). Fourteen is a
modern-device extension (SmartPort hard-disk emulators) the firmware tolerates; the units
combo's tooltip says so. The default of fourteen and the 2-14 range stay. Measured with
`roms/apple2e.rom`, the real EPROM and ProDOS 8 2.4 (`liron_chain`): the INIT scan numbers
sixteen units without complaint; ProDOS lists them all up to twelve (S5, S2, S4, S1, S6, S7,
two drives each, when those slots hold no disk device) and stops at thirteen with fourteen
on the chain: its device table has fourteen entries and S3,D2 stays /RAM's. So `kMaxUnits`
is 14 (`SmartPortBusDevice::kMaxUnits` too); a machine without /RAM can list all fourteen.

A count saved in `media_slotN_bays` wins over the default; 2 is the setting for a ProDOS
older than 2.4, which does not remap units 3+. `bayCount()` IS the unit count, so every
generic walk (restore, flush, eject-all, status-bar chips, media panel) sees the chain the
guest sees; `mountBay` refuses a bay past it, and `StorageCoordinator::setMediaBayCount`
refuses to shrink over a loaded bay. The count is configuration, not state; the snapshot
carries the full media mask as its last tail (the older byte held bays 0-7 only).

Host routing (`StorageCoordinator::lironSlot`): with no HDV, CFFA or SmartPort card, a Liron
is the boot target for hard disks and 3.5" disks alike: the Disk Library's HDV mount and
mount-and-boot (unit 0), its 3.5" route (`mountDisk35OnLiron`), drag-and-drop and the CLI
positional (`ensureHdvBootTarget` does not auto-plug a second card beside it). The notch
reaches every unit through `MountableMediaCard::setBayHostWriteProtected`. UI: *Internal
Disks & Media*, the `units` combo beside the card's name; the guest sees a new count at its
next boot.

Pinned by `liron_chain` (a 14-unit chain of seven hard disks and seven 3.5" disks booted off
a hard disk, 12, 8, 2; one disk in bay 5), `hdv_free_bay` (the library's routes) and
`storage_coordinator`.

## An empty bay is no drive

A bay takes a chain number at the INIT scan only if it holds a disk
(`ImageUnit::joinsChainAtInit`), so the drives present are numbered 1, 2, 3… in bay order
with no hole. Were every bay on the chain, one mounted disk would bring thirteen offline
UniDisks that fill ProDOS's device table, and a boot would find unit 1 (bay 0) empty. It is the rule `SmartPortCard::ensureChain` applies to a bay with no unit, here
with the medium as the one sign of a drive (this card has no type selector). It lives in
`SmartPortBusDevice`'s INIT (a slot that does not join is skipped), behind a virtual whose
default is "joins": the //c's and //c Plus's port, whose list is the SmartPort card's chain
already, is unaffected.

| Case | What the guest sees |
|---|---|
| One disk, in bay 5 of 14 | ONE unit: chain number 1 is bay 5, the INIT count (`$07F8`+slot, what STATUS unit 0 reports) is 1, ProDOS lists S5,D1 and boots from it. Boot from bay 5 in the UI is allowed when every bay before it is empty (`MediaBoot.cpp`) |
| A bay emptied after the INIT | keeps its number and answers "offline" until the next bus reset (the real drive is still on the cable); a disk put back is served at that number |
| A bay filled after the INIT | no number (a packet to it is refused) until the next bus reset, which the firmware issues before each INIT scan, e.g. at boot or on an explicit INIT. A drive plugged into a live chain is not seen either |
| Ctrl-Reset (the Apple's RESET line) | [C] With valid screen holes the Liron ROM keeps the count and sends no INIT, so `LironCard::onReset` must preserve the map: a resident ProDOS keeps its units. Clearing it would hand unit 1's reads and writes to a disk put into bay 0 after a boot from bay 5. Pinned by `smartport_liron_parity` |
| INIT `$05` unit 0 | [B] SmartPort TN #2 p. 515 resets the whole chain. [C] The [Liron ROM test](../audits/sources-research-2026-12-28/decisions.md#liron-unit-numbers) reads both disks after the rescan: bay 0 becomes unit 1, bay 5 unit 2 |
| Bays 0-1's Sony mechanisms (responder off) | unaffected: the bus is not in use |

The UI keeps BAY numbers (Internal Disks & Media, `--mount`, the drive rack,
`StorageCoordinator`, the Disk Inspector); "unit n" is only what the guest sees,
`LironCard::busBayForChainNumber`.

## Sessions and snapshots

The card's blob is `LIR2` (`LIR1` still loads): its own IWM, then the bus state. The map from
chain number to bay is the bus blob's id table, indexed by bay and written sparse
(`ids_[5] = 1`); `assigned_` is "one past the last slot that took a number", the count itself
wherever every slot joins. No record changed shape, so compatibility with 1.3.0 holds both
ways: a session saved by it (fourteen numbers) restores those numbers, and its guest's units
reach the same bays until it re-runs its INIT; a session saved now loads in 1.3.0, whose
truncation check (`ids_[assigned_ - 1] == 0`) holds on a sparse table too and whose canonical
re-capture writes the same bytes. Pinned by `smartport_bus_blob_compat` § 4 (both directions,
byte-for-byte round trip), `liron_chain` and `smartport_liron_parity` (a drive made empty
after the INIT, as the HLE card's empty unit; a bay never loaded, refused as the HLE card's
bayless unit is).

## Settings of cards without a keyspace

`LironCard`, `Dan2Card`, `AppleScsiCard`: `StorageCoordinator::genericMediaCard` (public
static, `StorageCoordinator_Persist.cpp`) picks any `MountableMediaCard` that is not a
SmartPort, CFFA or HDV card (those keep their own keys, which are on disk in every user's
settings) and persists its bays under `media_slotN_bayK_path` / `_writeback`, restored with
the same cwd anchors as the SmartPort units. A card whose chain length is a user choice
(`MountableMediaCard::bayCountChoices`, the Liron's 2/4/…/14) adds `media_slotN_bays`, applied
before its bays are restored.
