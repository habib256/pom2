# //c-class ROM banks, MIG and IWM mode register

How does POM2 map a //c or //c+ ROM, and what does the //c+ alternate firmware need to cold-boot?

Files: `src/MemoryProfile_IIcClass.cpp` (`IIcClassProfile`), `src/Memory.cpp` (`loadAppleIIRom`, `resetSoftSwitches`), `src/SystemProfile.h` (`profileUsesLowerRomHalf`), `src/SmartPortHub.h/.cpp`, `src/DiskIICard.h/.cpp`

## Which half of a 32 KB ROM

//e and //c dumps are both 32 KB with the firmware in OPPOSITE halves. `loadAppleIIRom` takes `pickLower16KFor32K`:

| Dump | Layout | `pickLower` |
|---|---|---|
| //e `apple2e.rom` | firmware in the UPPER 16 KB (file `0x4000-0x7FFF`), character ROM in the lower | false |
| //c `apple2c-32Kv0.rom`, //c+ `apple2cp.rom` | two 16 KB banks: bank 0 in the LOWER half (mapped at reset, cold start at `$FA62`), bank 1 in the upper (AppleTalk, MouseText, SmartPort), stashed in `IIcClassProfile::altFirmware_` | true |

- Both halves can carry valid-looking reset vectors, so the bytes cannot tell: **the profile is the source of truth**.
- `profileUsesLowerRomHalf()` is the one spelling of that choice. **Trap**: the //e slicing on a //c reboots into bank 1 with
  `$C028` dead. Every reload path must state the half; `iic_rom_bank_slice` scans the sources and refuses a
  `loadAppleIIRom(` call that leaves it unsaid.
- When the generic `apple2.rom` fallback resolves, the loader warns.

## `$C028` ROMBANK

MAME `apple2e.cpp:1884-1911 @ mame0289` flips `m_romswitch` on any `$C02x` access, read or write, when `m_isiic`; POM2 does the same through
`isIIcClass`. Alternate-firmware reads also need `IIcClassProfile::hasAltBank_` (32 KB ROM only; the switch is inert on a 16 KB one).
`resetSoftSwitches` clears `romBank_`, so a cold boot starts in bank 0. On II/II+/IIe, `$C02x` is the cassette.
Pinned: `system_profile_smoke::testIicRomBankSwitch`.

## INTCXROM is always on

A //c has no physical slots: the internal ROM is always at `$C100-$CFFF`. `internalIORom` dispatch is gated on
`(MF_INTCXROM || //c-class)` (MAME `apple2e.cpp:1606-1640 @ mame0289`, `update_slotrom_banks`), and `loadAppleIIRom` and
`resetSoftSwitches` set `iieMemMode |= MF_INTCXROM`. Pinned: `testIicInternalRomAlwaysMapped`.

## MIG (//c+ only)

[D] MAME `apple2e.cpp:617-723 mig_r/mig_w` @ `mame0289`. The profile holds `migRam[0x800]`, `migPage`, `migIntDrive`, `migHdSel`.
POM2 models the minimum for a cold boot. Two windows in the bank-1 expansion ROM, **only when `isIIcPlus && romBank_`**:

| Window | MIG offset | Role |
|---|---|---|
| `$CC00-$CDFF` | `0x000-0x0FF` | drive enable / disable, IWM reset. **Writes only**: a read is the ROM's byte ([C] its self-test sums it); [D] MAME `apple2e.cpp:3198-3203 c800_b2_int_r` @ mame0289 answers the floating bus there, which fails that self-test: not followed |
| `$CE00-$CFFF` (no A8) | `0x200-0x2FF` | MIG RAM + auto-increment, 3.5" head select, MIG page reset |

- 3.5"-side decodes go to `SmartPortHub::setMig35Sel` / `setMigIntDrive`; the hub's `recalc_active_device` is MAME's
  (`apple2e.cpp:743-784 @ mame0289`).
- **"Internal 3.5" selected" lives in two places**: `IIcClassProfile::migIntDrive_` (what the snapshot serialises) and
  `SmartPortHub::intDrive_` (what routes the IWM: derived, no section of its own). ROMSWITCH → bank 0 resets
  `migPage + m_intdrive + m_35sel` (MAME `:1904-1910 @ mame0289`), and POM2 clears both copies. A restore pushes `migIntDrive_` then
  `migHdSel_` into the hub (`setMigIntDrive` returns early on an unchanged value).
- `SmartPortHub::sel35_` (MAME's `m_35sel`) travels as an `S35` tail on the MIG section (`kSel35Magic`), so a restore keeps
  an external 3.5" selected. Pinned by `iwm_mig_snapshot`.
- `migWrite(0x40)` calls `iwmDevice->reset()`; the decoded bank-1 write to `$CC40` clears the Disk II mode copy too. A plain
  //c has RESET* wired to IWM pin 23, so Ctrl-Reset clears the mode with no MIG write: see
  [the schematic and test cases](../audits/bug-hunt-2026-12-20.md).
- The //c+'s 4× default is safe for the 3.5" boot: the frame budget scales the whole emuCycles-stamped machine (ProDOS at
  6.29 M cycles).

Checked against MAME and in agreement: the `$C02x` bank toggle on read and write across the whole range, the 16 KB ROM's
inertness, `$C019`'s latch, the VBL raise at scanline 192 under 262 and 312 lines, the `$C070-$C07F` acknowledge, IOUDIS, the
MIG windows byte for byte (but for the `$CCxx` reads above), the 16 KB `$C500` stub arming across reset and snapshot.

`iic_mig_hub_sync` pins the two copies, and two //c status reads (MAME's `c000_iic_r`): RDDHIRES at
`$C079/$C07B/$C07D/$C07F` (bit 7 = AN3 latched *inverted*: `$ED`, where the floating bus gives `$6D`) and RDVBLMSK at `$C041` (a program arms its frame IRQ and
reads the mask back; on the floating bus that is a coin flip). The native IOU mouse has its own snapshot section and is pinned by `iic_mouse_lle`.

## IWM mode register and write handshake on `DiskIICard`

MAME `iwm.cpp:122-135` read, `296-309 mode_w` @ mame0289. The card tracks `iwmMode` and `iwmWhd` (rests at `$BF`; in the
asynchronous mode it follows the nibble buffer, `iwmAsyncWriteStep`) and intercepts the `$C0nE/$C0nC/$C0nF` combinations in
both the LSS path and the legacy gate.

- **Why**: the alternate firmware's IWM probe at `$E512-$E522` and its write-ready loops at `$C8A6-$C8A9` / `$C960-$C965`
  need them. Without them the //c+ Monitor cold reset hangs before any banner.
- Plain Disk II software never drives Q6+Q7 to the mode-set state. The hooks exist only on an IWM machine
  ([`setIwmHost`](storage-iwm-disk2.md#iwm-hooks-on-the-disk-ii-card-diskiicardsetiwmhost)).
- On the 5.25-inch IWM path, even reads with Q6 high and Q7 low after the access return status. D7 follows the enabled drive
  while D5 is set, motor coast included; once D5 clears, the shared line reads high even with writable media mounted.
  See the [release-cycle assumption](../audits/bug-hunt-2026-12-20.md#hardware-follow-up).
