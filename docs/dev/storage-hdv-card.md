# ProDOS hard disk card (HDV, synthetic block model)

What does POM2's own HDV card answer on each register, what does its fabricated ROM do, and what happens at the edges (empty bay, RESET, half-written block, boot failure)?

Files: `src/ProDOSHardDiskCard.{h,cpp}`, `src/Block512Backing.{h,cpp}` (shared store), `src/ProDOSBlockCard.h` (image-management interface)

Label `hdv`, default slot 5, backed by `.hdv`/`.2mg`. **Deliberate divergence
from MAME**: no ATA/SCSI, no real ROM. The card fabricates its 256-byte slot ROM
(`buildRom`, hand-assembled 6502) and moves bytes by host `memcpy`: no GCR, no
flux. It mounts `.hdv`/`.2mg` directly (MAME accepts only CHD/raw) and needs no
ROM dump; it cannot execute real CFFA/SCSI firmware
([CffaCard](storage-cffa.md) does).

The card is POM2's **invention**: no MAME file and no datasheet to cite, so this
page *is* the reference, including the cases where the card does nothing. An
implementation that matches it runs `buildRom` unchanged. The model for this
depth is § 5.3 of the Host File Transfer Card design in
[sbabcoc/ReplicApple2Plus](https://github.com/sbabcoc/ReplicApple2Plus/blob/7733c083f7/TRANSFER-CARD.md):
its negative clauses (RESET does not clear the stash, rewind the reader or empty
the print spool) are the part worth copying (a later revision empties the spool
when RESET cuts a capture short).

## Register-level contract

**State**, per card except the medium: selected block (16 bits), byte cursor
(`streamOffset`, 0-511), per-block write latch, selected drive (0 or 1). Each
drive's medium is its own `Block512Backing`.

Device select, `$C080 + slot×16`:

| Off | Read | Write |
|---|---|---|
| `$0` | `$FF` | block low byte; cursor → 0 |
| `$1` | `$FF` | block high byte; cursor → 0 |
| `$2` | next byte of the selected block | next byte into the block |
| `$3` | status (below) | discarded |
| `$4` / `$5` | block count low / high | discarded |
| `$6` | selected drive in bit 7; bits 6-0 are 0 | drive select: bit 7 = drive 2 (ProDOS's `$43` verbatim), other bits ignored |
| others | `$FF` | discarded |

No write has an effect beyond those listed.

**The byte cursor**

- Advances on each `$2` read or accepted `$2` write, modulo 512: a transfer past
  the end wraps to the block's first byte, never into the next block.
- A write to `$0` or `$1` resets it **even when the value does not change the
  selected block**.
- A write to `$6` does **not** reset it: the next `$2` continues at that offset
  on the other medium.
- Does **not** advance on a declined access (empty bay, or a write refused by
  the latch). A declined read is `$FF`.
- RESET sets it to 0.

**A block is written whole.** Bytes are gathered in the card and go to the medium
when the cursor wraps. RESET, a write to `$0`, `$1` or `$6`, an eject or a swap
before that leaves the old block as it was: half a block never reaches the user's
file. A block begun and dropped reads back as before.

**The write latch.** The ROM decides write-protection once per block, so the card
does too: at `streamOffset == 0`, or on the first accepted write of a block, the
latch takes the medium's current protection, and **the notch is not asked again**
for the rest of that block. A medium protected mid-block does not lose the block
already promised (`Block512Backing::writeBlockLatched`). The latch clears when the
cursor wraps to 0 and on a write to `$0`, `$1` or `$6`.

**Status (`$3`).** With no medium in the latched bay it is exactly `$80`; bits 6
and 5 are **never** set there, because the ROM's error tail reads a clear bit 5
as "the bay is empty". With a medium:

| Bit | Meaning |
|---|---|
| 7 | always 0 (set means NO medium) |
| 6 | the medium is write-protected |
| 5 | the **selected block** is past the end, or the block in flight was cut by a medium swap (`failInterruptedTransfer`), until the next `$0`/`$1`/`$6` write |
| 4-0 | always 0 |

Bit 5 is what lets the driver fail an out-of-range transfer; without it both a
read and a write past the end return CLC "success", and a truncated `.hdv` looks to
ProDOS like a healthy volume full of `$FF`. The data
path itself stays forgiving (a read gives `$FF` per byte, a write is dropped), so
firmware that ignores bit 5 cannot hang.

**Block count (`$4`/`$5`).** 0 when the bay is empty. **Clamped to `$FFFF`**: an
exactly-65536-block (32 MiB) image must not truncate to 0, which ProDOS reads as
an empty volume (same rule in `SmartPortCard::blockCountByte`).

**Slot ROM.** A read of `$Cn00`-`$CnFF` has no side effect, so a debugger may read
it freely; writes are ignored. **No `$C800` window** (`takesC800()` stays false):
claiming it would starve the card that serves one
([memory map](../machine-reference.md#memory-map)).

**RESET** (`onReset`; power-cycle does the same): block 0, cursor 0, drive 1,
write latch clear. It does **not** eject, clear a dirty block, flush to the host
or change a write-protect state: unsaved writes survive, and the background
autosave decides when they reach the file.

## Two drives

Drive 1 and drive 2, the AppleWin HDD card's shape, and the ceiling of a plain
(non-SmartPort, `$Cn07≠$00`) block device: ProDOS names a unit by slot and one
drive bit, and ProDOS 8 2.4 remaps units 3+ only for a SmartPort card. More disks
go on [SmartPortCard](storage-smartport-card.md) (eight units by default, up to
fourteen).

- Drive 2 is in DEVLST from boot, empty until mounted; a disk mounted there later
  needs no reboot. Every hardware path reads the latched drive (`cur()`).
- Snapshot blob: `HDV2` (+ drive byte; `HDV1` loads as drive 1), or `HDV3` inside
  a block write (+ the 512 bytes being gathered).
- The single-image `ProDOSBlockCard` API means **drive 1** (`hdv_path`, HDV panel,
  host folder, CLI auto-plug, AI server), except `saveDirty`, `isBusy` and
  `tickActivityDecay`, which are card-wide.
- Drive 2 is bay 1 of `MountableMediaCard` (`bayCount()` = `kDrives`): Internal
  Disks & Media, status bar, eject-all, `blockBackings()` for the background
  autosave. Persisted as `hdv_path_drive2` / `hdv_writeback_drive2`, and through
  the rebuild snapshot (`primaryHdvDrive2`). The Disk Library's mount-only adds
  into drive 2 when drive 1 is taken.

## Slot ROM

| Address | Content |
|---|---|
| `$Cn01/03/05` | `$20/$00/$03` (ProDOS signature) |
| `$Cn07` | `$3C`: the four-byte autostart of the II+ and the Unenhanced //e boots it. AppleWin's HDD firmware signs the same way (`firmware/HDD/hddrvr.a65`, `start`: `LDA #$20 / LDA #$00 / LDA #$03 / LDA #$3C`). ProDOS 8 only treats `$00` as SmartPort, so the card stays a plain block device |
| `$Cn0A-$Cn0C` | `JMP $CnF2`, where Apple's Liron and the CFFA 2.0 have their entry, for software that carries the address instead of reading `$CnFF` (DOS.MASTER volumes) |
| `$Cn0D-$Cn1E` | autostart-scan test (boot failure, below) |
| `$Cn20` | boot routine; goes through the `$CnF2` entry too |
| `$CnE3` | boot-failure message |
| `$CnF2` | 8-byte driver entry: `LDA $43 / STA $C0n6 / JMP dispatch`. It sits above the message because the dispatch region is exactly full |
| `$CnFC/$CnFD` | medium size in blocks (`mediumSizeByte`); `$0000` = "ask STATUS", when empty or with two sizes mounted |
| `$CnFE` | `$17`: bits 5-4 = one extra volume, which makes ProDOS install `S<n>,D2` (measured: at `$07` it lists D1 only) |
| `$CnFF` | points at `$CnF2` |

**Results.** READ, WRITE and STATUS return `A = 0` on success: [B] ProDOS 8 TRM
§ 6.3.1 (of STATUS: "clear the carry, place a zero in the accumulator") and § 4.8
(no error = carry clear, A = `$00`). STATUS answers `$2B` on a protected medium
([B] UniDisk 3.5 Technical Note #3); the SmartPort card keeps the Liron's silence.

## HDV / SmartPort synthetic firmware: boot failure

Applies to both synthetic `$Cn20` boot routines (`ProDOSHardDiskCard`,
`SmartPortCard`). On a //e the autostart scan (`$FAB4-$FAD2`) stops at the first
slot that signs, so a card whose block 0 will not read (typically an empty bay)
must hand back to the scan, or the slots below are never tried.

They do what the real Liron firmware does (`roms/liron.rom` `$E90-$ED3`, i.e. its
`$CE90`): `LDX $00 / BNE err / LDX $01 / CPX $07F8 / BNE err / JMP $FABA`.
`$00=0`, `$01=$07F8=$Cn` is exactly the state the scan leaves when it `JMP
($0000)`s into a slot; `$FABA` re-enters the loop, which DECs `$01` and tries the
slot below. POM2 adds one test: the byte at `$FABA` must be `$A0` (the scan's
`LDY #imm`); on a //c it is `LDA $AC` and on the original Apple ][ not code at all.

Otherwise: restore CSW/KSW (after `PR#n` CSW points at the card), CROUT, Monitor
`PRERR` ("ERR" + bell), `JMP $E000`. The Liron's message path also ends in BASIC.

`SmartPortCard` keeps its `$Cn` page (the gaps are Liron identity bytes) and puts
the scan test in its `$C800` bank at `$CD30`, as a subroutine. **Trap**: on a //c
the card window closes at the first foreign `$C0xx` access, so the Monitor calls
are made from the `$Cn` page, never from `$C800`. On the 32 KB //c and the //c+
none of this runs (the machine's own `$C500` firmware is the controller).

## Storage shared with the CFFA

`Block512Backing`: in-memory image, 2IMG envelope (header + trailer preserved),
medium write-protect, dirty-block tracking, host-file write-back (on by default,
`pom2::mediaWritableByDefault()`; protection is the image's
[notch](../conventions.md)), host-folder volumes. Both cards implement
`pom2::ProDOSBlockCard`, so the HDV Library, disk-turbo and persistence target
either through `MainWindow::hdvDevice()` (the coordinator's `preferredBlock()`:
CFFA outranks HDV).

One image = one unit = one volume: multi-partition images are not supported here
or on the CFFA ([limits](storage-cffa.md#image-and-rom)).

## Tests

| Test | Pins |
|---|---|
| `hdv_two_drives` | the ROM driver on both drives; ProDOS lists S5,D1 + S5,D2 |
| `hdv_driver_result` | the full (carry, A) contract of every arm |
| `hdv_boot_scan` | the `$Cn07` autostart signature and the boot-failure path |
| `hdv_card_smoke` | card basics |
| `hdv_writeback_smoke` | header/trailer/WP/opt-in round trip |
| `hdv_mass_storage_smoke` | 32 MB boundary, 16-bit block addressing, `.2mg` data offset ≠ 64 |
| `storage_coordinator` | drive-2 persistence and mounts |
