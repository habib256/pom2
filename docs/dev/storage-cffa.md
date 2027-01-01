# CFFA 2.0 card (real firmware over an emulated ATA device)

What does the CFFA 2.0 emulation implement of the card and of ATA, and what do its firmware, RESET and EEPROM expect?

Files: `src/CffaCard.{h,cpp}`, `src/CffaCard_Session.cpp`, `src/AtaBlockDevice.{h,cpp}`, `src/Block512Backing.{h,cpp}`

A **real 4 KB firmware dump executed over an emulated ATA chip**, the image
stored as raw LBA. Ported from MAME `bus/a2bus/a2cffa.cpp`. DMA and interrupts are
unmodelled.

## CffaCard: bus decode

`SlotPeripheral + ProDOSBlockCard`; the decode mirrors `a2cffa.cpp`.

| Access | Effect |
|---|---|
| `$C0n0` | high-byte latch of the 8↔16-bit data path |
| `$C0n1` / `$C0n2` | read **or** write: mask / restore ATA reads (Run 6) |
| `$C0n3` / `$C0n4` | EEPROM write enable / lock |
| `$C0n6` | CS1: device control on a write (SRST holds BSY until it is cleared), alternate status on a read ([B] CFFA Manual 2.11 Table 9 and Listing 1). Both firmwares write `$06` then `$02` there before their first drive scan |
| `$C0n8` | ATA data, low byte + commit |
| `$C0n9-$C0nF` | ATA taskfile registers 1-7 (cs0) |
| `$CnXX` | `rom[off + slot*0x100]` |
| `$C800` | shared expansion; writes gated by the EEPROM lock |

**Run 6 read mask.** [B] [CFFA manual 2.11, Listing 1](https://dreher.net/projects/CFforAppleII/downloads/CFFA_Manual_2.11.pdf#page=30).
Masked reads cannot drain the ATA data register; writes and the local `$C0n0`
latch stay accessible. The mask survives RESET and travels in bit 1 of the
CFA1/CFA2 protection byte. With JP2 fitted the `$C0n3` override covers
`$C800-$C81F` only. See [the audit](../audits/bug-hunt-2026-12-20.md).

**Booting.** [C] The 6502 firmware has `$Cn07=$3C`, so **F8 Autostart boots it
natively**, except in slot 5 (`$00`, SmartPort: `PR#5`, [B] CFFA Manual 2.11
Table 6). The 65C02 firmware has `$00` in every slot; the enhanced //e scan does
not read that byte.

## Image and ROM

- **ROM**, user-supplied, 4096 bytes exactly: `roms/cffa20ee02.bin` (6502, CRC
  `3ecafce5`) / `roms/cffa20eec02.bin` (65C02, CRC `fb3726f8`). A plug-time probe
  picks the variant matching the CPU; the card type is hidden from Slot Config
  when absent. Source: dreher.net `Run6_CDROM.zip` (`Firmware/V2.0/`).
- **Image**: `.hdv`/`.2mg` raw LBA, mounted through the HDV Library. CHD backing
  is not implemented and is out of scope in the standing decisions.
- **One partition only**: the backing is capped at 65 536 blocks
  (`Block512Backing::kMaxBlocks`) and a 64 MiB file, so a multi-partition
  CompactFlash dump is refused at mount, though the firmware serves up to 13
  partitions of 32 MB, four by default ([B] CFFA Manual 2.11 p. 22 and Table 7
  p. 34, `$C800` Max32MBPartitionsDev0).
- **EEPROM settings** its menu S)AVEs (`$C800-$C81F`) are kept in the settings,
  `cffa_slot<N>_eeprom_6502` / `_65c02`, while they differ from the dump's;
  `roms/` is never written. Pinned by `storage_coordinator`.

## AtaBlockDevice: commands

ATA/IDE taskfile subset over `Block512Backing`, isomorphic to MAME
`ata_interface_device` cs0 access. [C] The CFFA 2.0 firmware issues three commands
only, IDENTIFY, READ and WRITE (each 4 KB dump holds one write to `$C08F,X`, a
routine that takes the opcode in A, reached by those three immediates); [B] the
firmware listing in manual 2.11 defines no other ATA code.

| Opcode | Behaviour |
|---|---|
| `$EC` IDENTIFY | see the word 57-58 trap; word 59 reports `$0100` or `$0101` (MULTIPLE setting). Does not step the address |
| `$20` / `$30` READ / WRITE SECTORS | multi-sector; `$21`/`$31` (without retries) are mandatory in ATA-2 |
| `$40` / `$41` READ VERIFY | no data; IDNF past the end |
| `$C4` / `$C5` READ / WRITE MULTIPLE | require `$C6` with count 1 |
| `$C6` SET MULTIPLE MODE | count 1 enables, 0 disables, larger disables and returns ABRT |
| `$7x` SEEK | IDNF past the end |
| `$90` EXECUTE DEVICE DIAGNOSTIC | Error `$01` ("Device 0 passed") and the post-reset taskfile, whatever the device bit ([B] ATA-2 rev 4c § 7.13, Table 11; `$00` there reads as "Device 0 failed") |
| `$91` | sets the CHS geometry. Zero sectors per track causes ABRT; media accesses then return IDNF until a valid `$91` or a reset |
| `$EF` SET FEATURES | accepts `$01 $02 $03 $55 $66 $81 $BB $CC` (ATA-2 Table 14 ∩ SanDisk CF Table 5-27); `$03` takes PIO default (`$00`/`$01`) and flow-control mode 0 (`$08`); anything else is ABRT (§ 7.29) |
| `$1x` RECALIBRATE, `$3C` WRITE VERIFY | optional, kept |
| every other opcode | **ABRT + ERR, no data, the other registers unchanged** ([B] ATA-2 rev 4c § 7.20, § 6.2.8): FLUSH CACHE, DMA, READ/WRITE BUFFER and LONG, and power management (§ 7.9 permits ABRT when the set is not implemented) |

**Data width.** Register 0 transfers 16 bits by default. `$EF` with `$01` selects
bytes, `$81` words. In byte mode each access to `$C0n8` transfers one byte over
D0-D7, IDENTIFY included.

**Addressing.** LBA28, or CHS through the geometry set by `$91`.
[B] [ATA-2 §§ 7.2, 7.18](../audits/sources-research-2026-12-28/decisions.md#cffa-drive-geometry)
define the translation and error recovery.

**The taskfile steps across a multi-sector transfer.** `nextSector` is MAME
`ata_mass_storage_device_base::next_sector()`: after every sector the address
moves on (LBA28 with the carry into the device/head nibble; CHS through the
latched 16 × 63 geometry) and the sector count counts down to 0. The registers end
on the last sector, as on a real card ([B] SanDisk CF OEM manual rev 12.0
§§ 5.1.11, 5.1.13, 5.1.14, reads and verify) and in MAME ([D] `atastorage.cpp`
@ mame0289, writes too). `advanceRegs_` is derived from the phase on a snapshot
restore, so the blob layout is unchanged.

**A transfer that crosses the end** moves the sectors the medium has, then ends in
IDNF with that sector's address in the registers and the residual count
(`failPastEnd`; SanDisk CF OEM manual, ATA-2 § 7.25).

**Trap: IDENTIFY words 57-58.** The firmware sizes partitions from words **57-58**
("current capacity in sectors"), NOT 60-61 (LBA28 total): leaving them zero gives
"Could not boot partition 1 / Err $28" (firmware `$CD35-$CD52` reads
`$C0n8`/`$C0n0` for them). `fillIdentify` sets 57-58 = 60-61 = total and word 53
bit 0 (current fields valid). That is POM2's policy, against [B] ATA-2 rev 4c
§ 7.15.25 (the product of words 54-56), which would shrink the volume the firmware
sees. A 65 536-block image says 65 535 there: the firmware's STATUS keeps 16 bits
of its last partition's size and would answer 0 blocks.

## RESET and power-on

| | RESET (`onReset`) | Power cycle (`onPowerCycle`) |
|---|---|---|
| ATA device | reset | reset |
| EEPROM write-enable latch | **survives** | re-protected |
| Read mask | survives | unmasked |
| Two SN74HCT373 data latches | survive (no clear input) | zeroed ([F] assumed initial contents) |

[B] CFFA 2.0B schematic: edge pin 31 → JP1 "Reset Enable" (factory-installed,
manual 2.11 Table 1) → IDE pin 1 / CF pin 41. [B] The CPLD has no reset input
(manual 2.11 Listing 1: every flip-flop `CLRN = PRN = VCC`), so
`CONFIG_ALLOW_WRITE` (set by `$C0n3`, cleared by `$C0n4`) survives a Ctrl-Reset.
JP1 and JP2 are modelled as installed.
[Audit](../archive/reset-wiring-2026-11-29.md) § 2.

**Post-reset taskfile.** [B] ATA-2 X3T10/948D rev 4c § 8.1.1 g / § 8.2.1 g: Sector
Count 01h, Sector Number 01h, cylinder 0, Device/Head 00h; § 8.1.1 h + Annex A.4:
Error 01h (diagnostics passed, no device 1).

**Feature reset.** [B] [SanDisk OEM rev 12.0 §§ 5.1.18-19](https://media.digikey.com/pdf/Data%20Sheets/M-Systems%20Inc%20PDFs/SanDisk%20CompactFlash%20Memory.pdf#page=74).
Power-on and RESET- restore 16 × 63 geometry, word transfers and disabled
MULTIPLE. Software reset (SRST through CS1) restores them unless `$EF`/`$66`
requested retention; `$EF`/`$CC` restores the default policy. The physical reset
resets the device regardless of `$66`.

The member initialisers of a never-reset `AtaBlockDevice` are SC 0, D/H `$A0`.
Every mount (`loadImage`, `adoptImage`, `loadImageFromBytes`), eject and cold boot
resets the device, so a guest only meets them on a card hot-plugged with no medium.

## Tests and debugging

| Test | Pins |
|---|---|
| `cffa_card_smoke` (ROM-gated) | the card, both data widths |
| `ata_block_device` | both widths, address stepping, post-SRST taskfile + geometry |
| `card_snapshot_state` | EEPROM latch and '373 kept by `onReset`, cleared by `onPowerCycle` |

- `POM2_TRACE_CFFA=1`; probe `tests/cffa_boot_dump --image X --slot N`.
- MAME cross-check ([D]): `mame apple2ee -sl7 cffa2 -hard1 <img>` (romset
  `~/mame_roms/cffa2/`).
