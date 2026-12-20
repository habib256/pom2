# Reset wiring of three cards: Workstation Card, CFFA 2.0, Uthernet (2026-11-29)

For each card, this audit covers where the Apple II bus RESET line (slot pin 31,
`RES'`) goes and what each chip does at a bus reset and at power-on. It
documents only: no source file was changed, nothing was built, no test was run.
Every claim carries its grade (CLAUDE.md). The downloads are in the session
scratchpad (`wiring/`). None of them is in the repo, and the ROM is quoted only
as short excerpts.

What POM2 does today, for all three cards: `EmulationController::hardResetLocked`
(`src/EmulationController_Reset.cpp:43`) and `softReset` (`:96`) call
`SlotBus::reset()`, which calls `onReset()` on every card. `coldBootLocked`
(`:128`) calls `SlotBus::reset(true)`, which calls `onPowerCycle()`
(`src/SlotBus.cpp:360-365`). The default `onPowerCycle()` is `onReset()`
(`src/SlotPeripheral.h:173`), and none of the three cards overrides it. So a
cold boot does exactly what a Ctrl-Reset does on each of them.

---

## 1. Apple II Workstation Card (820-0204-B)

### 1.1 What the sources establish

**Schematic.** Mark Aikens' reverse-engineered KiCad schematic of a real
820-0204-B board: <https://github.com/markadev/AppleII-RevEng/tree/main/Apple-II-Workstation-Card>,
pinned at commit `c36f316b` (2025-12-26), `Schematic.pdf` sheet 1 "Reset" block
and sheet 2 "SCC and Memories". It was traced from the iron, so it is graded
**[A]**, but it is a third party's trace and POM2 has not re-checked it. The
ROM that repo publishes (`341-0358-A_ROM_U5.bin`) has the same SHA-1 as POM2's
`roms/341-0358-A.bin` (`59c8e8c8…`).

- **[A] Bus RESET does not reach the CPU directly: it goes through a reset
  supervisor.** Edge pin 31 `~{RESET}` → U19 **TL7705ACP** pin 2 `~{RESIN}`.
  U19 pin 5 `~{RESET}` (pull-up R8 47k) drives the local net **`~{LRESET}`**.
  U19 pin 7 `SENSE` watches +5 V through R5 22 Ω, and C19 0.1 µF sits on `CT`
  (pin 3).
- **[B] What the supervisor does.** TI TL77xxA data sheet SLVS028K (rev.
  2016-09), § 8.1 and § 8.3.2: the outputs stay active during power-up and
  under-voltage, then remain active for `td = 1.3 × 10⁴ × CT` after release,
  i.e. **1.3 ms** with 0.1 µF. The outputs are open collector (§ 9.1).
  `RESIN` is the "Reset input" (pin table, § 5). So the card CPU leaves reset
  about 1.3 ms after the Apple's, and also gets its own power-on reset from
  SENSE.
- **[A] Where `~{LRESET}` goes.**
  - U10 **G65SC02P-3** pin 40 `RESET` (the card CPU is a GTE 65SC02).
  - U15 **74HCT175** pin 1 `/MR`, the "Soft Switch" block.
  - The custom ASIC U11, pin 34 `RESET`.
- **[A] Nothing else on the card has a reset input.** The SRAMs (HY6264 +
  62256) have none. The SCC (Z85C30) has no RESET pin: its /RD and /WR come
  from the ASIC (`~{SCC_RD}`, `~{SCC_WR}`), and the trace does not show
  whether the ASIC pulls both low at once during `~{LRESET}` (the Z8530
  hardware-reset condition).
- **[A] The soft switch is cleared by RESET.** In U15, D0-D3 come from `LD0-3`,
  clocked by the ASIC's `SWITCH_WR`, and `/MR` = `~{LRESET}`:
  - Q0' drives `~{SRAM_A13_EN}`.
  - Q1 drives `PASSTHRU_MA15`, which drives the base of Q1, a 2N3906 that
    pulls MA15 high. Q1' drives `~{PASSTHRU_MA15}`, which enables U13B, the
    gate that passes the ASIC's MEM_A15 onto MA15.
  - Q2' and Q3' drive the red and green LEDs.

  After reset, Q = 0, so **MA15 is forced high**: the upper half of the 27512
  is mapped, which is the half whose vector table POM2 boots from.
  **[C]** The firmware writes this latch at `$7C00`, and only bit 1 changes
  the ROM half. That matches U15 Q1, so `$7C00` is U15. The decode inside the
  ASIC is not visible, so this identification is an inference.
- **[A]/[F] The host has no visible way to reset the card CPU.** Nothing
  apart from U19 drives `~{LRESET}` in the trace. But U19's output is
  open-collector with a pull-up, so ASIC pin 34 could pull it too, and the
  trace cannot tell an input from an output.
- **[C] What the firmware does at the reset vector** (card address = file
  offset in the power-on half; RESET vector `$C000`, `$FFFC`):
  - **Every reset is destructive at four bytes.** `$C036-$C05F` writes
    `$40..$43` to `$0000/$2000/$4000/$6000` (the RAM-size probe).
  - **The shared page is rebuilt every time.** `$C0DA-$C0E3` copies ROM
    `$C3DA-$C4BC` to RAM `$0200-$02E2` (the host's `$Cn00` window).
  - **There is a warm-start mark.** `$C0F9: LDA $01FC / EOR #$A5 / EOR $01FD /
    BNE $C106 / JMP ($01FB)`. This is the Apple II power-up-byte idiom. If
    `$01FD = $01FC ^ $A5`, the firmware jumps through the vector at `$01FB`.
    Otherwise the cold path (`$C106-$C112`) writes vector `$C118` and the mark.
    In this ROM nothing else writes `$01FB-$01FD` (a byte search finds only
    these two sites), so both paths continue at `$C118`.
  - **The SCC is software-reset on both paths.** `$C144 JSR $F0A7` programs
    the SCC from the table at `$F0D5`. Its first pair is `09 C0`: **WR9 =
    `$C0`, Force Hardware Reset** (Zilog UM010902 WR9 D7-D6, as quoted in
    `src/Scc8530Device.cpp:968`; graded [B] through that quote, not re-fetched
    here).
  - **The POST clears RAM `$0300-$1FFF` on both paths.** `$C147 JSR $EF05` →
    `$EF4F`: pages `$03-$1F` are pattern-tested, then each byte is left at
    `$00` (`$EF87-$EF89`). The firmware deliberately **saves `$0AE4` and
    `$084E` on the stack** around that test (`$C13C-$C143`) and restores them
    afterwards (`$C176-$C17B`). Those two bytes are meant to survive a reset
    of the card. `$084E` is a mode flag set from a host command (`$9325-$932A`).
    `$0AE4` is LAP-layer state (`$E976-$E98D`). Their exact meaning is not
    decoded.
  - **The node byte is forgotten on every reset.** `$C181 STZ $02F0`, and
    `$02F0` is the `$CnF0` node address of the header.
- **[B] The user guide confirms a restart drops the session.** *Apple II
  Workstation Card User's Guide* (scan, mirrors.apple2.org.za `…/Network/Apple II Workstation Card/Manuals/`),
  ch. 2, "Working with programs on the file server" (p. 25 of the scan):
  restarting the workstation instead of logging off "start[s] a waiting period
  on the network". So a restart loses the server session. The guide says
  nothing about the card's reset line. Neither do AppleTalk Tech Note #6
  (Strnad, July 1989) or the "AppleTalk Technical Notes" collection.
- **[D] There is no MAME driver to compare against.** No Workstation Card
  exists in MAME `src/devices/bus/a2bus/` at `mame0287`.

### 1.2 What POM2 does

`src/WorkstationCard.cpp:110-137` (`onReset`, also called from
`startCardCpu:100`) does the following on **every** bus reset:

- zeroes all 28 KiB of card RAM (`:114`);
- zeroes every I/O latch (`:115`);
- sets `romBase_ = 0x8000` (`:116`);
- clears the timer, IRQ and entropy (`:117-125`);
- calls `scc_.reset()` (`:126`) and `cardCpu_->hardReset()` (`:132`).

There is no `onPowerCycle` override.

### 1.3 Verdict: warm reset too strong

- **Correct:** restarting the card CPU, and resetting the ROM half
  (`romBase_`, `latch_[0xC]`, i.e. U15 `/MR`).
- **Too strong:** zeroing RAM. SRAM has no reset input. On the iron, a
  Ctrl-Reset leaves the warm-start mark, `$084E`, `$0AE4` and `$2000-$6FFF`
  intact (apart from the probe bytes). The firmware then takes `JMP ($01FB)`.
  POM2 always takes the cold path, and loses the two bytes the firmware goes
  out of its way to keep.
- **Harmless but unbacked:** `scc_.reset()` on the hardware side. The firmware
  issues WR9 `$C0` itself on every path, so the outcome after `$F0A7` is the
  same either way.
- **Too weak on the cold side, in principle:** a power cycle is not
  distinguished from a reset. With today's code this is masked, because the
  RAM fill happens on both.

### 1.4 Recommended change (applied 2026-11-29, see CHANGELOG)

- **`onReset()`:**
  - Remove the `std::fill(ram_…)` at `:114`.
  - Keep `romBase_ = 0x8000` and `latch_[0xC] = 0`. Tag them
    `[A] markadev 820-0204-B trace @ c36f316b: ~{LRESET} → U15 74HCT175 /MR`.
  - Keep `cardCpu_->hardReset()`. Tag it `[A] … ~{LRESET} → U10 pin 40`.
  - Keep `scc_.reset()`, tagged as an [F] stand-in that matches the [C]
    WR9 = `$C0` at `$F0A7`.
  - Keep clearing the other latches, the timer flag and `postFailed_`, tagged
    `[F] ASIC U11 internals`. The firmware rewrites `$7000`, `$7800`, `$7900`,
    `$7A00` and `$7B00` in its POST anyway.
  - Optionally, start the card CPU 1.3 ms of bus cycles late
    (`[B] TL7705A td = 1.3e4·CT, CT = C19 0.1 µF`). Only do this if a test
    shows a host routine racing the `$0200` page copy.
- **New `onPowerCycle()`:**
  - Fill `ram_` with a deterministic stand-in. Zeros are fine: they fail the
    mark, since `0 ^ $A5 ^ 0 ≠ 0`, and so does MAME's `00 FF` fill. Tag it
    `[F] SRAM power-up content is undefined`.
  - Then call `onReset()`.
- **Pin it with a test:** after a warm reset, the card PC passes `$C103`
  (the `JMP ($01FB)`) and `$084E` keeps a planted value. After a cold boot,
  the PC goes through `$C106`.

### 1.5 What remains [F], and how to settle it

| Unknown | Cheapest settlement |
|---|---|
| Can ASIC U11 pin 34 drive `~{LRESET}` (a host-controlled card reset)? | On a real card, scope U19 pin 5 while the host writes each `$C0n0-$C0nF`. Or read the ASIC's pin direction off a decapped die or an Apple service document for 637-6104. |
| Does the ASIC pull SCC /RD and /WR low together during `~{LRESET}`? | Two-channel scope on the Z85C30's /RD and /WR during a Ctrl-Reset. |
| What the ASIC clears: latches `$7800-$7B00`, the timer, the `$C800` claim. | Read each latch over `$CnXX`/firmware right after a Ctrl-Reset on a real card. `SlotPeripheral.h` already lists the `$C800` release as [F]. |
| SRAM power-up content. | Not worth settling: the firmware never depends on it. |
| `$7C00` = U15. | Continuity from the 74HCT175's CP (pin 9) to the ASIC's `SWITCH_WR` (pin 50), then the ASIC address decode. |

---

## 2. CFFA 2.0 (Rich Dreher, CompactFlash/IDE)

### 2.1 What the sources establish

All three documents are on mirrors.apple2.org.za,
`Apple II Documentation Project/Interface Cards/Storage/CFFA Card/`:

- **[B] the schematic**, `Schematics/CFFA Schematic 2.0B.pdf` (rev B, Altium,
  one A1 sheet);
- **[B] the manual**, `Manuals/CFFA Manual 2.11.pdf` (2008-05);
- **[B] the CPLD sources**, `Source Code/CFFAv2.0CPLDLogic/appleidelogic.tdf`
  (v2.0) and the manual's Listing 1 (AHDL v2.1, pp. 29-30).

- **[B] RESET reaches the drive through a jumper, not through the CPLD.**
  - Edge pin 31 "Reset" → **JP1 "Reset Enable"** pin 1.
  - JP1 pin 2 → 40-pin IDE header pin 1, R1 47k pull-up, and CompactFlash
    socket **pin 41 `-IDE_RESET`**.
  - The manual's Table 1 (p. 10) says: "JP1 Reset Enable. **Factory Default:
    jumper installed.** Connects Apple bus reset signal to CF/IDE device
    reset." Its p. 20 adds: "Reset of the CF card will occur when the Apple
    performs a reset, as long as the CFFA's reset enable jumper JP1 is
    installed."
  - With JP1 out, the device's RESET- is held high by R1: no Apple reset
    reaches the drive.
- **[B] The CPLD has no reset input, and nothing in it is cleared by RESET.**
  Every flip-flop in both AHDL versions is instantiated with `CLRN = VCC,
  PRN = VCC`, and no RESET pin appears in the pin report. That includes the
  `$C800` enable, `/C800_FF = SRFF(!/CFFF, !/IO_SEL, …)`, and v2.1's
  **`CONFIG_ALLOW_WRITE = SRFF(!ENABLE_CONFIG, !DISABLE_CONFIG, 7Mclk, VCC,
  VCC)`**: set by `$C0n3`, cleared by `$C0n4`, and nothing else. So **a bus
  reset does not re-lock the EEPROM config window**, and does not release
  `$C800`. The second point agrees with `SlotPeripheral.h:156`.
- **[B] The software unlock is narrow, and only in v2.1.** It covers only
  `$C800-$C81F`: `/CONFIG_DATA_RANGE = A5 # … # A10 # /IO_STRB`. Everything
  else is gated by the JP2 jumper (`/EEPROM_WP`). The v2.0 CPLD (runs 4-5)
  has no soft unlock at all (manual p. 13 and Table 1, JP2).
- **Power-up clarification, 2026-12-20.** [B] The 5 V part on the
  parts list is the ATF1502AS. Its [data sheet, p. 6](https://ww1.microchip.com/downloads/en/DeviceDoc/ATF1502AS-ATF1502ASL-5V-32-Macrocell-CPLD-Data-Sheet-20006619A.pdf#page=6)
  specifies register initialization subject to supply and clock conditions.
  [Atmel-8989, p. 6](https://ww1.microchip.com/downloads/aemDocuments/documents/OTH/ApplicationNotes/ApplicationNotes/Atmel-8989-CPLD-ATF15-POR-Hysteresis_Application-Note.pdf#page=6)
  identifies the POF2JED setting as reset hysteresis. The previous
  reading treated it as a reset enable. [F] POM2 assumes the fitted
  polarity gives both latches the low defaults of Listing 1.
- **[B] The high-byte latches U1/U3 (SN74HCT373) have no clear input.** They
  keep their content across a reset.
- **[B] What a hardware reset does to the drive.** ATA-2 X3T10/948D rev 4c,
  <https://stuff.mit.edu/afs/sipb/contrib/doc/specs/protocol/ata/d0948r4c.pdf>:
  - § 8.1.1 (p. 60), after RESET-: the device sets BSY, "may revert to its
    default condition", then sets **Sector Count = 01h, Sector Number = 01h,
    Cylinder Low = 00h, Cylinder High = 00h, Device/Head = 00h**. § 8.2.1
    (p. 61) says the same for SRST.
  - § 7.2 (p. 21): the device "shall enter [the default translation mode]
    following a reset".
  - ATA-3 X3T13/2008D rev 7b § 6.2 narrows that to "following a power-on
    reset". Elsewhere it is "may revert".
  - **[B] For a real CF card the answer is "yes, even on SRST".** SanDisk
    *CompactFlash Memory Card Product Manual*, Lit. No. 20-10-00038 Rev 10.1BA
    (2003-09), § 5.1.17 (Set Features): "POR defaults the number of heads and
    sectors … The default setting is to revert to the POR defaults when a
    soft reset occurs" (unless SET FEATURES 66h). Its pin table: in True IDE
    mode, pin 41 `-RESET` "is the active low hardware reset from the host".
- **[C] The CFFA firmware expects the drive to come back busy after an Apple
  reset.** `CFFAv2.0.s` (2008-04-27), `Boot:` waits `BootTimeDelayTenths`
  "in case the CFFA RESET jumper is enabled". `ResetBusIfFirstTime_ClearMiscFlags`
  issues its own SRST (`$06`, then `$02`, to the device control register)
  once per power-up, keyed on the screen hole `$478+slot = $A5`.
- **[D] MAME** `src/devices/bus/a2bus/a2cffa.cpp:173-182` @ `mame0287`:
  `reset_from_bus()` sets `m_writeprotect = true` and `m_inwritecycle = false`.
  It **does not reset the ATA device**. `ide_hdd_device_base::device_reset`
  (`atastorage.cpp:899-933`) restores the image's geometry only the first time
  (`!m_can_identify_device`). On both counts the schematic and the CPLD source
  above overrule it.

### 2.2 What POM2 does

- `src/CffaCard.cpp:130-137` `onReset`:
  - sets `writeProtect_ = true` (following MAME);
  - calls `ata_.reset()`;
  - zeroes `lastReadData_` and `lastWriteData_`.
- `src/AtaBlockDevice.cpp:33-54` `reset`:
  - error 0, features 0, **sector count 0, LBA0/1/2 0, devHead `$A0`**;
  - status DRDY|DSC, ready at once;
  - geometry back to 63/16.

  The comment there says `$91` "survives a SOFT reset — ATA-2 §9.16". The same
  `reset()` runs on SRST (`:400-403`).
- `src/CffaCard.cpp:207-212`: `writeProtect_` gates **every** `$C800-$CFFF`
  write.
- There is no `onPowerCycle` override.

### 2.3 Verdict: warm reset too strong on the CPLD side, right on the drive side

- **Correct:** `ata_.reset()` on a bus reset (JP1 installed, factory default),
  and the geometry going back to default on both hardware and soft reset,
  which is the SanDisk CF behaviour.
- **Too strong:** `writeProtect_ = true` on a bus reset (the CPLD latch has no
  clear), and clearing the '373 latches.
- **Wrong cite:** the AtaBlockDevice comment's "ATA-2 §9.16". ATA-2 rev 4c § 9
  is timing, and its § 7.2 says the opposite.
- **Small register mismatch:** POM2's post-reset signature is SC 0, SN 0,
  DH `$A0`; the spec has SC 1, SN 1, DH 0.
- **Follow-up, 2026-12-20.** The write gate now matches the CPLD range
  `$C800-$C81F` with JP2 fitted. See [the tests](bug-hunt-2026-12-20.md).

### 2.4 Recommended change (applied 2026-11-29, see CHANGELOG)

- **`CffaCard::onReset()`:**
  - Drop `writeProtect_ = true`. Tag the absence:
    `[B] CFFA Manual 2.11 Listing 1 (CPLD v2.1): CONFIG_ALLOW_WRITE = SRFF(…, VCC, VCC), no reset input; [D] MAME a2cffa.cpp:178-182 @ mame0287 re-locks — overruled`.
  - Keep `ata_.reset()`, tagged
    `[B] CFFA 2.0B schematic: edge 31 → JP1 → IDE pin 1 / CF pin 41; manual Table 1, JP1 factory-installed`.
  - Stop clearing `lastReadData_` and `lastWriteData_`
    (`[B] SN74HCT373, no clear`).
- **New `CffaCard::onPowerCycle()`:**
  - `writeProtect_ = true`
    (`[B] ATF1502AS data sheet p. 6, registers initialized at power-up. [F] fitted polarity`);
  - zero the two latches (`[F]` stand-in);
  - `ata_.reset()`.
- **`AtaBlockDevice::reset()`:**
  - Set `sectorCount_ = 1`, `lba0_ = 1`, `lba1_ = lba2_ = 0`, `devHead_ = 0`
    (`[B] ATA-2 rev 4c § 8.1.1 g / § 8.2.1 g`).
  - Keep the geometry reset on both paths.
  - Replace the comment with the § 7.2 and SanDisk § 5.1.17 citations, and say
    that a non-SanDisk ATA-3 device "may" keep it.
- **Optional:** a "JP1 Reset Enable" card setting (default on) that skips
  `ata_.reset()` in `onReset` when off.
- **Separately, not a reset matter:** narrow the soft-unlock gate to
  `$C800-$C81F`, and model JP2 if the whole-EEPROM write path is wanted.

### 2.5 What remains [F], and how to settle it

| Unknown | Cheapest settlement |
|---|---|
| Do CONFIG_ALLOW_WRITE and CS_MASK both start low on a production Run 6? | Verify the fitted register polarities or capture the chip enables on the first write to $C81F and read of $C0nF after power-up. |
| Which runs carry CPLD v2.1 (soft unlock) and which v2.0. | The manual says Run 6 = v2.1. A card's own JTAG readback settles a given board. |
| Does a non-SanDisk CF card keep IDP geometry across SRST or RESET-? | It is vendor-specific (ATA-3 "may revert"). Read the card's IDENTIFY words 54-56 after `$91` and then after a reset. |

---

## 3. Uthernet (a2RetroSystems, CS8900A on an IP Dragon module)

### 3.1 What the sources establish

- **[A] (photo) The card is two boards.** a2RetroSystems' card photos
  (mirrors.apple2.org.za, `…/Network/a2Retrosystems Uthernet Card/Photos/`)
  show a carrier with a **74LS04**, a **74LS139**, a 20-pin buffer and
  passives, holding an **Invector IET8900 "IP Dragon"** module that carries
  the CS8900A. The *Uthernet User Guide* (same folder, scanned; OCR in
  scratchpad) has no schematic and no word on reset.
- **[B] The module's RESET pin goes straight to the chip, and the module has
  no EEPROM.** IET8900 data sheet, Rev PB1 (2004-06-16), same folder
  `Datasheets/IP Dragon.pdf`:
  - p. 1 pinout: **J1 pin 6 = RESET**.
  - p. 2 schematic: J1.6 → CS8900A pin 75 `RESET`, with no other component on
    the net. J1.7 → AEN, J1.8 → /IOR, J1.9 → /IOW.
  - **`EEDI` (pin 6) tied to GND**, and `EECS`, `EESK`, `EEDO` unconnected:
    **no EEPROM.**
  - SA8/SA9 strapped, so the base is fixed at `0300h`.
- **[B] What the CS8900A does at reset.** Cirrus Logic CS8900A Product Data
  Sheet DS271F4 (Aug 2007), mirrored as `Datasheets/Cirrus Logic 8900A_F4.pdf`:
  - § 3.3.1.1 p. 19: "a chip-wide reset whenever the RESET pin is **high**
    for at least 400 ns … all circuitry and registers in the CS8900A are
    reset". The pin is active **high**, while slot pin 31 is active low.
  - § 3.3.1.2 / 3.3.1.3: power-up and power-down resets at about 2.5 V.
  - § 3.3.1.5: SelfCTL bit 6 is a chip-wide reset. § 4.4.18 p. 64: "RESET is
    an Act-Once bit … cleared as a result of the reset".
  - § 3.3.2 p. 20: self-configuration takes typically 10 ms, then INITD.
  - § 3.3.3 p. 20: PacketPage pointer = `3000h` after any reset.
  - § 3.3.4 p. 20: "If EEDI is low, an EEPROM is not present and the CS8900A
    comes out of reset with the default configuration shown in Table 4"
    (p. 21; it has no IA row).
  - § 4.6.2 p. 71, the Individual Address: "If the CS8900A is not able to load
    the IA from the EEPROM, then **after a reset this register is
    undefined**, and the driver must write an address to this register."
- **[C] What drivers assume.** IP65 `drivers/cs8900a.s` @ `25a9c5aa`, the
  `reset:` routine: SelfCTL `$0040` (chip-wide reset), then RxCTL, then **it
  writes the IA at `$0158-$015D` every time**, then LineCTL `$00D3`. The
  *Uthernet User Guide* (Contiki chapter) sets the MAC as a software setting:
  "change this only if you have multiple Apple II contiki systems". That is
  consistent with a card that stores none.
- **[D] The emulators disagree.**
  - MAME `src/devices/bus/a2bus/uthernet.cpp:55` @ `mame0287`:
    `reset_from_bus() { m_netinf->reset(); }`, a full chip reset on Ctrl-Reset.
    `src/devices/machine/cs8900a.cpp:334-337` keeps the IA with the comment
    "spec: mac address is undefined after reset. real HW: keeps the last set
    address". The file header says it was ported from VICE (Spiro
    Trikaliotis). The comment names no measurement or card.
  - AppleWin `source/Uthernet1.cpp:1033-1039` @ `0aee064a`:
    `Reset(powerCycle)` re-runs `Init()` (IA zeroed) **only on a power
    cycle**, and does **nothing** to the chip on Ctrl-Reset.

### 3.2 What POM2 does

- `src/UthernetCard.cpp:59-72` `onReset`:
  - calls `chip_.reset()` and `backend_->nicReset()`;
  - its comment says "Ctrl-Reset on a real Apple II does pull the slot RESET
    line, and the CS8900A honours it".
- `src/Cs8900aDevice.cpp:240-319` `reset` is a full register reset.
  At `:313-315` it rewrites `mac_`, under "Spec says the MAC is undefined
  after reset; real hardware keeps the last programmed address".
- The constructor stamps `kDefaultMac` once (`src/UthernetCard.cpp:37`).
- There is no `onPowerCycle` override, so a cold boot keeps whatever IA the
  previous guest wrote.

### 3.3 Verdict: still unknown on the card, and a cold boot that is too weak

- **The card wiring is unknown.** Whether pin 31 reaches J1.6 at all is not
  documented. If it does, it must pass through an inverter, and the 74LS04 is
  the only candidate on the carrier. That is **[E]**, an inference from the
  parts list, not a trace.
- **The chip side is known [B]**, and no source backs POM2's "keeps the last
  programmed address": that claim is **[E]**, inherited from VICE through
  MAME. Since the module has no EEPROM, the data sheet makes the IA
  *undefined* after every reset, including power-on. Keeping it across a
  Ctrl-Reset is therefore a legitimate stand-in, but it must be labelled [F].
- **Too weak:** keeping it across a **power cycle**. That models storage the
  card does not have.
- No driver found depends on either choice: IP65 rewrites the IA after every
  reset.

### 3.4 Recommended change (applied 2026-11-29, see CHANGELOG)

- **`UthernetCard::onReset()`:**
  - Keep `chip_.reset()`, but relabel its comment:
    `[F] Unknown whether the carrier wires slot pin 31 to IET8900 J1.6 (via its 74LS04); MAME uthernet.cpp:55 @ mame0287 assumes yes, AppleWin Uthernet1.cpp:1033 @ 0aee064a assumes no`.
- **`Cs8900aDevice.cpp:313-315`:** keep the IA, re-graded as
  `[B] DS271F4 § 4.6.2 p. 71: undefined after reset without EEPROM; [B] IET8900 PB1 p. 2: EEDI tied to GND, no EEPROM; [F] keeping it is POM2's stand-in (VICE/MAME claim, no source)`.
- **New `UthernetCard::onPowerCycle()`:** call `chip_.reset()`, then
  `chip_.setMacAddress(configured MAC)`. That is the UI value, or
  `kDefaultMac`, as the [F] stand-in for "undefined". Then `nicReset()`. Store
  the configured MAC in the card, rather than only in the chip, so that the
  power cycle can restore it.
- **Optional, [B] § 3.3.2:** clear INITD for about 10 ms of bus cycles after
  a reset. Only do this if a driver is found that polls it.

### 3.5 What remains [F], and how to settle it

| Unknown | Cheapest settlement |
|---|---|
| Is slot pin 31 wired to IET8900 J1.6 (through the 74LS04)? | Continuity on a real Uthernet: edge pin 31 → a 74LS04 input; that gate's output → module header J1 pin 6. Software-only alternative: write RxCTL (`$0104`) ≠ `$0005`, press Ctrl-Reset, read it back. `$0005` means the reset reached the chip. This fits the measurement disk (`docs/measurement_disk_plan.md`). |
| Does the real CS8900A keep the IA across RESET or SelfCTL reset (data sheet: undefined)? | Same disk: write an IA, issue SelfCTL `$0040`, read `$0158-$015D`. Then the same across Ctrl-Reset. |
| Do any carrier revisions differ? | The serial number on the sticker plus a photo of the back of each revision. |

---

## Summary

| Card | Bus RESET reaches… | Evidence | POM2 `onReset` today | Verdict | Change (applied 2026-11-29) |
|---|---|---|---|---|---|
| Workstation Card | U19 TL7705 `RESIN` → `~{LRESET}` → 65SC02 RESET, U15 '175 `/MR`, ASIC pin 34, released 1.3 ms late. Not the SRAM; not the SCC (the firmware does WR9 `$C0`). | [A] markadev trace @ `c36f316b`; [B] TI SLVS028K; [C] ROM `$C0F9`, `$C13C`, `$F0D5` | Zeroes all RAM, latches, SCC; CPU restart. | **Warm reset too strong.** RAM survives on the iron; the firmware has a warm mark and keeps `$084E`/`$0AE4`. | Keep RAM in `onReset`. Add `onPowerCycle` = fill RAM, then `onReset`. |
| CFFA 2.0 | JP1 (factory-installed) → IDE pin 1 and CF pin 41 directly. **Not the CPLD.** | [B] schematic 2.0B, manual 2.11 Table 1 (p. 10) and p. 20, CPLD AHDL v2.0/v2.1; [B] ATA-2 § 8.1, SanDisk § 5.1.17 | Re-locks the EEPROM config window, ATA reset, clears latches. | **Warm reset too strong** on `writeProtect_` and the '373 latches; **correct** on the ATA reset. MAME [D] overruled twice. | Drop `writeProtect_ = true` from `onReset`, set it in `onPowerCycle`. Fix the ATA signature (SC 1, SN 1, DH 0) and the "§9.16" cite. |
| Uthernet | Module J1.6 = CS8900A RESET (active high), [B]. **Carrier wiring undocumented.** No EEPROM ([B], EEDI grounded). | [B] DS271F4 §§ 3.3, 4.6.2; IET8900 PB1; [C] IP65; [D] MAME vs AppleWin disagree | Full chip reset; IA kept. | **Still unknown** whether RESET is wired. IA "kept" is [E]; it must be [F]. **Cold boot too weak** (IA survives a power cycle). | Relabel comments. Add `onPowerCycle` that re-stamps the configured MAC. |

**The cheapest single act that would settle the most** is one Ctrl-Reset test
on a real Uthernet: write RxCTL, reset, read it back. Next is a scope on the
Workstation Card's U19 pin 5 while the host pokes `$C0nX`. The CFFA needs no
measurement for the reset question: its CPLD source and schematic are primary
documents.
