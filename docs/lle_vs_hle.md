# LLE vs HLE in POM2

Where POM2 emulates the *silicon* and where it emulates the *contract* —
subsystem by subsystem, with the evidence and the reason.

This is a companion to the [MAME ↔ POM2 parity dashboard](audits/emulation-parity.md#mame--pom2-parity-dashboard).
The dashboard answers *"how faithful is the port?"*; this document answers the
prior question: *"faithful to what — the chip, or the service the chip
provides?"* A subsystem can be a verbatim MAME port **and** high-level
emulation at the same time (`ImageWriter`), or POM2-original **and** low-level
(`CassetteDevice`). The two axes are independent.

## Table of contents

- [The panel in the GUI](#the-panel-in-the-gui)
- [The two axes](#the-two-axes)
- [The POM2 scale](#the-pom2-scale)
- [Master table](#master-table)
- [The interesting cases](#the-interesting-cases)
- [Where the HLE seams show](#where-the-hle-seams-show)
- [The decision rule POM2 actually follows](#the-decision-rule-pom2-actually-follows)
- [Candidates to move down the stack](#candidates-to-move-down-the-stack)
- [Orthogonal: host-side machinery](#orthogonal-host-side-machinery)

## The panel in the GUI

`Help → Abstraction Levels (LLE / HLE)` renders this document's master table
**live** (`AbstractionCatalog.*` the catalog, `AbstractionLevels_ImGui.*` the window; `MainWindow::
renderAbstractionPanel` supplies the machine state). Since 2026-08-30 the
window is a single table — legend chips, a filter box, four columns — with all
of this document's prose living in the row tooltips. It adds the two things a
Markdown file cannot:

- **Which level is running right now.** The "Now" column reads *live*,
  *degraded* or *not plugged* per subsystem, sourced from the card ROM-state
  accessors (`DiskIICard::usingBitLss`, `ClockCard::romFromDump`,
  `GrapplerCard::isRomLoaded`, `SmartPortCard::isLironRomLoaded`). This is the
  first of the two mitigations proposed under
  [Keeping a level once you have it](#keeping-a-level-once-you-have-it) — the
  panel says *degraded*, not merely *missing*, which is the distinction that
  was invisible.
- **The switchable boundaries, as in-row buttons.** The six subsystems that
  ship both levels — Mouse Card (L0 MAME ⇄ H1 AppleWin), ProDOS block storage
  (L2 CFFA ⇄ H1 HDV), printer interface (L2 Grappler+ ⇄ H1 synthetic), CCS 7710
  serial (L2 7710-03 PROMs ⇄ POM2's page), DAN ][ (L2 its EPROM ⇄ POM2's page)
  and the colour pipeline (L1 OpenEmulator ⇄ H1 artifact LUT) — carry a "Switch"
  column: the side in use says so, the other side offers a `use L0`-style
  button right on its row. The five card pairs swap the card **in place, in its
  own slot** and restart the machine (the tooltip warns); the colour pipeline
  is a render-path change and is instant. A side is greyed when the dump it needs
  is missing, with the reason in the tooltip — offering a switch that would
  silently land on the fallback would repeat the exact mistake the panel
  exists to expose.

The catalog is static data mirroring the master table below. **Edit the two
together**: the doc carries the evidence, the panel carries the conclusion.
The catalog (`AbstractionCatalog.cpp`) is meant to be a
subset of this table — it has no rows for the SmartPort bus,
the //c external port, the printer sound or PostScript, which are not cards
the picker offers. Every card the Slot Configuration picker *does* offer has
one, and `abstraction_catalog` fails the build's tests when a new card arrives
without it (CARDS-001, 2026-11-07).

## The two axes

**Fidelity** (the dashboard's axis) — how closely the implementation tracks its
reference: *verbatim* → *partial-verbatim* → *POM2-original* → *scaffold*.

**Abstraction level** (this document's axis) — *where* the emulation boundary is
cut:

- **LLE** — the boundary is the chip's pins. POM2 models internal state
  machines and timing; the guest's own firmware (ROM dump) runs on top and
  cannot tell the difference. Guest-visible timing is emergent, not asserted.
- **HLE** — the boundary is the *service*. POM2 intercepts a call, a register
  protocol, or a byte stream, and produces the correct *result* on the host.
  Timing and internal state are asserted, not emergent.

The failure modes differ. LLE fails by being *incomplete* (an unmodelled edge
hangs the firmware — see the //c+ IWM boot scan spinning at `$F0FC`). HLE fails
by being *out of contract* (software that pokes a register the abstraction never
had gets a plausible-but-wrong answer, and nothing hangs — it just silently
diverges).

## The POM2 scale

Five levels, from silicon to pure host function:

| Level | Name | What it means | Canonical POM2 example |
|---|---|---|---|
| **L0** | Silicon | Internal state machine + cycle timing modelled; a real ROM/firmware dump executes on top | Disk II LSS (P6 PROM), M68705 mouse MCU, IWM |
| **L1** | Chip-faithful | Full register/protocol model at bus timing; firmware-invisible internals deliberately skipped | 6522 VIA, AY-3-8910, CS8900A, uPD1990AC |
| **L2** | Real firmware, host device | The card's **real ROM executes**, but what it drives is a host implementation, not the original chip | CFFA 2.0 (real 4 KB firmware → emulated ATA taskfile → host block store) |
| **H1** | Synthetic firmware | POM2 hand-assembles a slot ROM; guest 6502 code is real, but the register protocol behind it is invented and the work happens on the host | `ProDOSHardDiskCard`, `PrinterCard`, `MouseCardAppleWin` |
| **H2** | Host function | No guest-visible hardware at all; the function happens on the host and the result appears out-of-band | `ImageWriter`, `FloppySoundDevice`, `bootFromSlot` |

L0–L1 is the LLE half; H1–H2 is the HLE half. **L2 is the interesting middle**:
authentic guest code, synthetic device. It is POM2's preferred compromise
whenever a ROM dump exists but the chip behind it does not need to.

## Master table

| Subsystem | Level | What is actually modelled | Why not lower |
|---|---|---|---|
| **6502 / 65C02 / Rockwell / WDC** (`M6502`) | **L0** | Instruction-stepped with cycle totals; recorded Tom Harte `65x02` sweep: 244 of 256 NMOS opcode files pass (the 12 JAMs only halt); WDC decimal SBC matching the corpus ([D]) incl. interdigit carry | The Apple's 65C02 runs the NCR table ($x7/$xF/$CB/$DB are 1-byte, 1-cycle NOPs); card coprocessors run the Rockwell/WDC superset, where WAI waits for an interrupt and STP halts until reset |
| **Z80 core** (`Z80`) | **L0** | zexdoc + zexall clean; MEMPTR/X-Y flags modelled, "both modelled, not approximated" (`Z80.h`) | — |
| **SoftCard Z80** (`softcard`, `SoftCardZ80`) | **L1** | Real DMA bus arbitration, 6502 halted per instruction slice; CP/M 2.2 boots MAME-oracle-identical | — |
| **ALS CP/M Card** (`AlsCpmCard`) | **L1** | Same arbitration; two banks and the Apple window read off ALS's CP/M 3.01C; the clock (phase 1 / 16384, cleared by the acknowledge cycle), the Apple's /IRQ on /INT and on an IN's D0, and the undecoded bank port read off ALS's schematic (rev A, 1983); a third party's dump of the map PROM confirms the window, not where it ends; CP/M Plus boots and drives an SSC | Each Apple access is one bus cycle synced to an edge; the card's own crystal phase is not modelled |
| **SoftCard II** (`SoftCardIICard`) | **L1** | Not a bus master: a 6 MHz Z80 on its own 64 KB beside the 6502, an Am2950 latch pair + status at `$C0n0/1`, reset at `$C0n3`, boot mode feeding the Z80 from the latch (izapple2's model); Microsoft's CP/M 2.28B boots | No schematic: the boot-mode WAIT is an undone and re-run instruction, and the 6 MHz clock is the advertised one |
| **PCPI Applicard** (`ApplicardCard`) | **L1** | MAME `a2applicard` latches, ROM overlay, reset and NMI, the port decode of PCPI's schematic; PCPI's CP/M 2.2 boots from the real v9 ROM | The empty CTC socket is left empty; the ROM's four wait states rest on an inferred link (E8-E9) |
| **Premium SoftCard //e** (`PremiumSoftCard`) | **L1** | Aux-slot Z80 on the aux RAM, the text-page SRAM, `$C07E`, the A15 flip, the I-register call — read off Microsoft's CP/M 2.25/2.26, both boot and run GBASIC | No schematic: Z80/6502/video RAM contention not modelled; the status gate on bit 6 is a reading the software does not force |
| **Saturn 128K** (`SaturnCard`) | **L1** | Eight language cards, MAME `ramcard128k` decode, Saturn's own write-enable rule (two accesses to an odd address, a read or a write; Apple's card counts reads only), INH per direction | — |
| **Memory / MMU / IOU / RamWorks** | **L1** | Soft switches, aux paging, LC banks, power-on `00 FF` pattern, **per-cycle floating bus** (vapor lock) | God-object split pending; behaviour already at L1 |
| **Display** (`Apple2Display`) | **L1** | Beam-raced per-byte column reconstruction from a cycle-stamped video-event log; mid-scanline mode splits at 280/560 px | A true per-scanline incremental renderer (MAME style) is the remaining L0 step — a one-way page flip is replayed exactly when the video write log covers the frame, and shown full-frame otherwise |
| **Composite NTSC** (`ColorCompositeOE`) | **L1** | 14.318 MHz 1-bit signal → FIR demod (Y @ 2.0, C @ 0.6 MHz) → YUV→RGB, PAL line-phase | Pure-analog IIR-on-signal deferred as academic (TODO, *5–10 d*) |
| **Colour burst per scanline** (`ColourBurst`, `BurstMonitor`, `Apple2Display_Burst.cpp`) | **L1 Apple / L1 monitor** | The Apple side at gate level: CLRGATE' state by state from the TEXT switch's beam-stamped access (Sather Fig. 8.5), the PAL R-Y switch toggling on each CLRGATE' fall and its carrier reversing through the coupling, GR+2 clearing the colour word (LS175) on text. The monitor side at block level: a TDA3560-class PAL decoder (burst-keyed H/2 identification into an integrator, the PAL bistable it corrects, the killer, the delay line) and GSSquared's AppleColor killer for NTSC; nothing keyed to a program or a picture. Applied per line in every colour pipeline (DEV § Colour burst per scanline) | The reversal time constant and the decoder's thresholds are fitted to two photographs [F]; the A.C.C., the reference PLL and the transient across a mode change are not modelled (steady state) |
| **Artifact-colour LUT modes** (`ColorNTSC`, `ColorCompMedium`, `ColorComp4Bit`, `ColorAppleWin`) | **H1** | MAME-derived dot-pattern tables for the first three modes; AppleWin uses a distinct precomputed four-phase × 4096-history LUT derived from its IIR filters. Rendering looks up decoded colours rather than demodulating a live signal | The OE pipeline performs signal demodulation at render time. AppleWin's precomputation still comes from a filter model, rather than MAME's pattern palette; see [the mode comparison](graphics_modes_comparison.md#9-colorapplewin) |
| **Speaker** (`SpeakerDevice`) | **L0** | Derived from MAME `spkrdev.cpp:74-398 @ mame0289`: 4× oversample, 64-tap windowed sinc, 0.995-pole DC blocker — since 2026-10-05 the window is a Blackman, each intermediate sample integrates its full fractional-cycle window, and the DC-blocker pole is rate-adjusted (0.995 at 44.1 kHz), so no longer verbatim (pinned `speaker_audio_quality`); the II / //e amplifier's 30 ms hold and release is modelled from a scope trace (`kHoldCycles`, pinned `speaker_smoke`) | — |
| **Cassette** (`CassetteDevice`) | **L1** | Real `$C020` flip-flop / `$C060` comparator sign; the guest's Monitor loops time real zero-crossings out of a host WAV | — |
| **Mockingboard / Phasor** (`Via6522`, `Ay3_8910`, shared `AyPsgSynth.h`) | **L1** | T1/T2, IFR/IER, port latches + DDR, CA1 edges, AY counters/LFSR/envelope. The same card answers as the **Mockingboard 4c** on the //c-class internal connector (`$C400-$C4FF`, settings key `iic_expansion_card`; `MockingboardCard::setMockingboard4c`) | Documented skips: SR, CA2/CB1/CB2 handshake, PB6 pulse counting — no POM2 card wires them |
| **SSI263 speech** (`Ssi263`) | **L1 registers / H1 audio** | Register bank, A/!R handshake and IRQ modes follow the AppleWin reference. Durations follow the data sheet (4096 x (16 - R) x (4 - D) XCK periods, as sixteen slots); three voices (`ssi263_voice`): the chip model computed from its parameter ROM (`Ssi263Native`, the default when `roms/ssi263a.bin` is installed), AppleWin's recorded PCM blob per phoneme (the default otherwise), and a register-driven formant synthesiser ported from Casso's, constants grade F | The real chip is an analog formant synth; AppleWin's blob is the only extant recorded reference (MAME's `ssi263hle.cpp` is a Votrax SC-01A placeholder), and nothing validates the formant voice against a real chip |
| **Echo+ TMS5220C + 2×AY** (`echoplus_tms`) | **L1** | TMS5220C FIFO/LPC/lattice/DAC, one VIA and two AY8913s with CPU-timed stereo audio; the board's status toggle, held write, crossfeed and speech filter from its traced schematic | Immediate command interface; physical pin delays and analog output calibration remain unvalidated |
| **Floppy mechanical sounds** (`FloppySoundDevice`) | **H2** | Host sample playback, driven by `emuCycles`-stamped phase strobes. Two banks (`FloppySoundDevice::Bank`): MAME's 10-WAV seek/spin set (default) and the Virtual ][ Disk II recordings, loaded only from a local, gitignored `roms/virtual_ii_sons/` | Nothing on the bus to model — it is literally acoustics |
| **Printer mechanical sounds** (`PrinterSoundDevice`) | **H2** | A recorded ImageWriter II bank (`roms/printer_samples/`, the default when present), else **synthesised** bandpassed-noise grains per character / line feed, ported from web-a2e's `printer-sound.js`; an optional user-supplied Virtual ][ "Matrix Printer" loop replaces grains when selected and decoded | Nothing on the bus to model |
| **DiskImage / WOZ** | **L0** | Bit-cell / flux-transition store; `getNextTransition` verbatim MAME `floppy.cpp` | `.dsk` has no flux, so its bitstream is *reconstructed* (sync-FF padding ≥ 5) — exactly what real hardware infers |
| **Disk II** (`DiskIICard`) | **L0** | Real 341-0028-A **P6 LSS PROM** indexed per LSS cycle when `diskii_p6.rom` is present; real P5A boot PROM when `disk2.rom` is, otherwise POM2's own (`DiskIIBootRom.h`); per-drive angular position vs MAME `m_revolution_start_time` | Without an explicitly loaded P6 dump, non-WOZ media can use the legacy H1 32-cycle nibble gate. Without the P6 dump a WOZ is read and written by POM2's own sequencer (`DiskIICard::ownSequencerStep`); the embedded Apple table is gone since 2026-10-29. The spindle is at speed at once: spin-up is not modelled ([B] Shugart SA400 OEM manual 54102-2 p. 2: 1 s) |
| **IWM** (`IWMDevice`) | **L0** | Verbatim MAME `machine/iwm.cpp`: `m_active`/`m_rw`/read-walker/write-window state machines | Only sub-CPU-cycle Q3 phase unmodelled |
| **SmartPortHub / Sony35Drive** | **L0/L1** | Zoned GCR, LSTRB register strobes, DSKCHG latch polarity per MAME `floppy.cpp:560/672/723 @ mame0289` | — |
| **CFFA 2.0** (`CffaCard` + `AtaBlockDevice`) | **L2** | **Real 4 KB firmware dump executes** over an ATA taskfile model isomorphic to MAME's `cs0_r/cs0_w` | ATA layer skips DMA / IRQ / SMART; CHD backing is not implemented and is closed as out of scope in the standing decisions |
| **CFFA3000** (`Cffa3000Card`) | **H1** | Synthetic SmartPort firmware with eight configurable image units, using the existing block and media stack | The AVR firmware, dynamic slot RAM, CF/USB browser, and automatic virtual Disk II slot are not emulated. Configure an ordinary Disk II card in another slot for floppy images. This is distinct from CFFA 2.0's ATA hardware. |
| **SuperDrive slot** (`superdrive`, `SmartPortCard`) | **H1** | Synthetic ProDOS block service for 400/800K GCR and 1.44 MB MFM images; writes into existing CRC-valid MFM MOOF sectors preserve the rest of the capture | The 341-0438-A ROM, SWIM registers and card 65C02 do not execute |
| **HDV card** (`ProDOSHardDiskCard`) | **H1** | Hand-assembled 256 B slot ROM + an invented 4-register streaming port; `deviceSelectRead/Write` = host `memcpy`. No GCR, no flux, no ATA | Deliberate: mounts `.hdv`/`.2mg` directly with **no card ROM dump required** |
| **SmartPort card** (`SmartPortCard`, Liron-class) | **L2** (the live Abstraction Levels panel says L2; this table used to say "H1 + L2 veneer", which described the same thing in two letters) | The whole 256 B slot page **and** the full 2 KB `$C800` bank come from `roms/liron.rom`; only the HLE service entries (`$Cn00-02`, `$Cn0A-12`, `$Cn20-E2`) are overlaid, routing to POM2's own `$CE00` 6502 SmartPort handler; block moves are host memcpy. Both public entries now open with the real firmware's `BIT $CFFF` — see the case study | The separate `liron` card executes the controller firmware over an IWM. Its UniDisk drive-side 65C02 runs downloaded routines only (`UniDiskProcessor`); blocks are the protocol responder's |
| **SmartPort bus** (`SmartPortBusDevice`) | **H2 — the protocol, answered** | The UniDisk 3.5's side of the SmartPort bus at the byte level: REQ/ACK on PH0/SENSE, sync + `$C3` frame, 7-byte header, odd section + seven-byte groups with bit-7 markers, 4-and-4 checksum, `$C8`; INIT / STATUS (+DIB type `$01` subtype `$00` for a UniDisk, `$02`/`$20` for an HDV, empty or not) / READ / WRITE served from any block backing. Read out of `roms/liron.rom` with POM2's own disassembler; the //c's bank 1 is the same code | The drive-side 65C02 runs only for CONTROL $05-$07 on a Liron: for blocks the protocol is the contract, and both firmwares that speak it boot through it (`liron_boot35`, `iic_external_smartport`) |
| **//c external 3.5" port** (`IIcExternalSmartPort`) | **L2 registers + H2 device** | A second `IWMDevice` used purely as a register tracker behind `$C0E0-$C0EF` on the 32 KB //c, claiming only the bus's accesses; the machine's own `$C500` firmware runs unmodified and finds the slot-5 card's units on the wire. On the //c+ the same responder rides the machine's shared IWM, and the ROM's own boot probe (`$F223`, bank 1) finds it (`IIcClassProfile::servesExternalSmartPort`) | The one IWM the real //c has is split in two here so the 5.25" stays on `DiskIICard`'s LSS — `iic_diskii_no_iwm_conflict` says why |
| **//c-class $C500 stub** (16 KB //c fallback) | **H1** (the panel's word; "machine-level lie" below is the reason, not a second level) | A `$C500-$C5FF` hole punched through the //c's forced INTCXROM, armed only by an explicit GUI/CLI boot — **plus, since 2026-08-30, the stub's `$C800-$CFFE` expansion bank**, gated by `iicCardWindow_` (opened by a fetch in the stub's page, closed by any `$C0xx` access outside its device-select). Off on the 32 KB //c and on the //c+ whenever the port above is live (`Memory.cpp:2049-2051`, `armOk`) | The 16 KB dump carries no 3.5" firmware to run; 32 KB //c and //c+ firmware handles external SmartPort devices through the bus responder. See [the case study](#the-day-the-hle-stub-met-the-memory-system) |
| **ProDOS host folder** (`ProDOSVolume`) | **H1 authoring / L0 runtime** | POM2 *fabricates* a valid ProDOS volume image once; from then on the guest does genuine block reads through the real filesystem code | The fabrication is the abstraction; nothing below it is faked |
| **Super Serial Card** | **L1 chip / L2 firmware** (H1 fallback) | 6551 ACIA register-faithful. Since 2026-09-26 Apple's **real 2 KB EPROM 341-0065-A** (`roms/ssc_341-0065-a.bin`, fetched from `pom2_firm` — the repo tracks no firmware) executes from `$Cn00` and the `$C800` window and reads both DIP banks (`SuperSerialCard::loadFirmware`, `SlotCardFactory::loadSuperSerialFirmware`; pinned `ssc_firmware`). Without the dump — and on the //c, whose ports are not slots — the hand-assembled page (PR#n/IN#n hooks + Pascal 1.1 ID block) is the fallback | — |
| **Uthernet I** (`Cs8900aDevice`) | **L1** | Port of MAME `machine/cs8900a.cpp` (VICE lineage), corrected to the data sheet (hash index, ISQ, RxMISS, loopback), packet-level | RX is pull-mode — POM2 has no `device_network_interface` push bus |
| **Uthernet II** (`W5100Device`) | **L1 — and see below** | Register/socket model per AppleWin + WIZnet datasheet; each W5100 socket owns a real host BSD socket | **The chip is itself an offload engine** — host sockets *are* the faithful model, not a shortcut |
| **FujiNet card** (`FujiNetCard`) | **H1 + relay** | Synthetic slot ROM relays device calls over SP-over-SLIP (loopback TCP or USB CDC-ACM); controller device-count status is local, and the optional built-in `N:` service handles plain HTTP in POM2 | Peer-backed functions remain off-box; the local `N:` is a plain-HTTP host service, not full FujiNet firmware. References are the published spec and FujiNet AppleWin fork; MAME has no FujiNet device |
| **Network transport** (`NetworkBackend`) | **H2** | Null / Loopback / libslirp user-mode NAT / POM2's built-in NAT (`BuiltinNatBackend`, where there is no libslirp) | Outbound-only by design: no root, no TAP/pcap. The built-in NAT answers DNS from the host resolver instead of relaying it |
| **Clock card** (`ClockCard`) | **L2** | uPD1990AC bit-bang state machine per MAME `upd1990a.cpp`, driving the **real Thunderware Rev 1.3 EPROM** — `roms/thunderclock_u9_v1.3.bin` is fetched into `roms/` (`pom2_firm`; the repo tracks no firmware) and `tryLoadDump()` runs from the ctor, 2 KB mirrored into `$C800-$CFFF`. Synthetic ROM is the fallback only | Already there. The dump settled the 40-bit-vs-48-bit shift-register question by disassembly (`$CACF` emits 4 CLK × 10 = 40), and **NEC's own data sheet confirmed it from the other side on 2026-11-01** — Fig. 1 is headed "40 Bit Shift Register" (`1983 NEC Integrated Circuits for Consumer Use`, pp. 792-805, bitsavers) |
| **CCS 7710** (`Ccs7710Card`) | **L2 firmware / L1 chip** (H1 page as the switchable alternative) | A 6850 ACIA (status, master reset, interrupt enables) on MAME `ccs7710`'s decode (A0 only), with CCS's **real 7710-03 PROMs** executing when `roms/` holds them. The switch `ccs7710_firmware` swaps in POM2's own `$Cn00` page, written to the PROMs' behaviour (ID bytes, ACIA set-up, echo, IN#n with its cursor, terminal mode, Ctrl-A/R/T); `ccs7710_card` runs both and compares | The line is infinitely fast (TDRE always set) and goes to a spool, not a host port. POM2's page has its own loop timing, so RNDL counts differently while input waits |
| **DAN ][ Controller** (`Dan2Card`) | **L2 firmware / H1 ATmega** (H1 page as the switchable alternative) | The **real 512-byte EPROM** executes (both pages, switched by the 8255's port C bit 0) against an 8255 in mode 2; the ATmega's command set (status, read, write, SAFEREAD, version) is answered at the protocol, after izapple2 `cardDan2Controller.go`. The switch `dan2_firmware` swaps in POM2's page (ID bytes, SAFEREAD boot of block 0, a ProDOS driver at `$CnFF`); `dan2_card` boots ProDOS on both and compares every driver call | The ATmega is not executed; one image per SD slot; no boot menu |
| **E-Z Color Graphics Interface** (`EzColorCard` + `TMS9918`) | **L1** | The decode of BYTE's schematic (A0 only: every even `$C0nX` data, every odd one register) and its jumper JP2 (/INT to NMI by default as published, IRQ, or open) over POM1's TMS9918A: four modes, sprites with the 5th-sprite and collision flags, the VDP access window enforced, a progressive raster synced to the CPU's in-flight cycle | The card's composite encoder is not modelled: the picture is the VDP's RGB palette |
| **No-Slot Clock** (`NoSlotClock`) | **L1** | Full DS1216E SmartWatch 64-bit pattern-match state machine driven by both reads and writes in the active clock window (`NoSlotClock::interceptRead` / `interceptWrite`), against **Dallas's own data sheet** since 2026-11-01 (`1992 Dallas Semiconductor Product Data Book`, pp. 5-22..5-25) | One divergence kept on purpose: the DAY register's oscillator / RESET control bits are read back as 0 and ignored on a write, so a guest cannot stop POM2's clock — see `NoSlotClock.cpp` |
| **Printer card** (`PrinterCard`) | **H1** | Synthetic ROM whose entire job is the PR#n CSWL/CSWH hook + a 4-byte trampoline; the data port spools to a `std::vector` | No PROM dump. The Pascal 1.1 signature IS emitted (`$Cn05=$38`, `$Cn07=$18`, `$Cn0B=$01`, `$Cn0C=$10` — class 1 in the high nibble, `PrinterCard.cpp:177-180`, `PascalPrinterRom.h:45`) so ProDOS publishes the card in its device list, and since 2026-09-29 the `$Cn0D-$Cn10` entry table and its PINIT / PREAD / PWRITE / PSTATUS routines are real (`pom2::assemblePascalPrinterEntries`; pinned `printer_card_smoke`) |
| **Grappler+** (`GrapplerCard`) | **L2** | **Real 4 KB Orange Micro EPROM executes**; status byte, register decode, `$C800` banking, S1 DIPs line-cited against MAME `grappler.cpp` | `/STROBE` 7-clock pulse collapsed to instant — the synthetic printer consumes at latch time, so no observer exists |
| **Grappler (1981)** (`grappler1`, `GrapplerClassicCard`) | **L2** | Port of MAME `grappler.cpp:227-434 @ mame0289`: the **real 2 KB eps-1 EPROM** (`roms/grappler_eps-1.bin`) executes, one `$Cn00` page per slot, the whole ROM at `$C800`; status / strobe / ACK-latch registers. ROM-gated: without the dump the slot is left empty (`SlotCardFactory.cpp:295-333`) | The printer behind it is a `CentronicsPrinter` (instant when ready, byte held while not) |
| **Apple Parallel Interface** (`pic`, `AppleParallelCard`) | **L2** | Port of MAME `a2pic.cpp`: the **real 512-byte PROM 341-0057** (`roms/341-0057.bin`) executes, both firmwares selected by SW1:6; status, ACK latch, autostrobe, IRQ enable. ROM-gated like the Grappler | Not modelled: the strobe-length timer, the strobe/ACK polarity switches, the 500 ns strobe at `$C0n5`, the X3/X5 jumpers (`AppleParallelCard.h:41-43`) |
| **ImageWriter II** (`ImageWriter` — `IwModel`: eleven heads, C. Itoh, Epson and Diablo) | **H2** | Host-side printer: full control language, 4-band ribbon, 8/24-pin bit images, PNG/PDF export. **Not a bus device at all** | There is no Apple II hardware here to emulate — the printer sat on the far side of a cable |
| **LaserWriter PostScript** (`PostScriptRender`) | **H2 — by delegation** | The PostScript stream is handed to a host Ghostscript run as a separate, supervised process (`ChildProcess`); the page comes back as a raster | A PostScript interpreter would be larger than the rest of the printer subsystem and never faithful (`PostScriptRender.h`) |
| **Videx Videoterm** (`videoterm`, `VidexVideotermCard` + `Hd6845Crtc`) | **L2 firmware / L1 CRTC** | Port of MAME `a2videoterm.cpp`: the **real Videoterm firmware** executes from `$CnXX`/`$C800`, over an HD6845S register file (MAME `mc6845.cpp` write masks, readable subset and cursor rule; the blink counts fields, as Hitachi's sheet and a measured 6845 do) and 2 KB of banked VRAM, drawn through the card's own character ROMs into a 720×216 picture that replaces the Apple's while TEXT and AN0 are on. ROM-gated (firmware + normal char set; `SlotCardFactory.cpp:335-395`) | The CRTC has no raster timer: the owner paints the frame whole and the blink is a function of emulated time (`Hd6845Crtc.h:20-28`). The bus decode (A0 to the 6845, page latches, `$C800` release) follows the card's schematic V8010 where MAME differs. Which picture the monitor shows is not in MAME; the AN0 rule follows the firmware and izapple2 |
| **Videx UltraTerm** (`ultraterm`, `VidexUltratermCard` + `Hd6845Crtc`) | **L1** | Port of MAME `a2ultraterm.cpp`: the real 4 KB firmware's PR#3 drives an HD6845S, 4 KB of video RAM, the card's two control registers (video switch, attributes) and its own character ROM, 80 to 160 columns. ROM-gated | The 6845 frame is painted whole, not raster by raster ([DEV](../DEV.md#videx-ultraterm-videxultratermcard)) |
| **VidHD** (`vidhd`, `VidHDCard`) | **H1** | Began as a port of AppleWin `VidHD.cpp`; the card's SoCs and firmware are not modelled, its **contract** is — the `$Cn00-02` signature, eight write-only registers latched off motherboard writes (`$C021 $C022 $C029 $C02B $C034 $C035 $C068 $C06E`: text and border colours along the beam in the firmware's own table, DHGR monochrome, the `$C06E` pause), and with SHR on a 640×1000 picture painted whole from the CPU's aux bank (320, 320 + fill, 640) with the scan-line gap; the Control Panel's choices | No SHR raster effects, no extended text modes or text firmware, no per-Video-Mode artifact rules, no card-side memory copy; //e only (DEV § VidHD) |
| **Mouse card — MAME** (`MouseCard`) | **L0** | **M68705P3 MCU executing its real 2 KB program** at half a machine cycle per bus cycle (2 MHz input, ÷ 4 inside) + MC6821 PIA + quadrature edge generation | The PAL16R4 sequencer is skipped; its one visible output, the PB0 sync latch, is answered by the ROM's contract (`MouseCard::beamOnSyncLine`) |
| **Mouse card — AppleWin** (`MouseCardAppleWin`) | **H1** | Same slot EPROM, but the MCU is a C++ command-byte state machine (`$00 SET` … `$90 TIME`); position copied from the host delta | Ships *because* the MCU program ROM is not always available |
| **//c IOU mouse** (`IIcMouse`) | **L1** | The motherboard mouse circuit: the unmodified system ROM over the IOU axis / edge / IRQ registers, MAME's input sampling (one X0/Y0 transition per 65 unaccelerated bus cycles). No slot ROM, no PIA, no MCU (`IIcMouse.h:6-7`) | — (the live panel already lists it as `iicmouse`) |
| **Joystick / paddles** | **L1** | Real `$C070` RC discharge timing sampled at `$C064-$C067` bit 7 | — |
| **Mockingboard C / Sound II** (`mockingboard_c`) | **L1 + L1/H1 speech** | The A/C card's 2×VIA + 2×AY, plus an `Ssi263` selected by address bit A6 — writes to `$Cs40-$Cs7F` and `$CsC0-$CsFF` reach it (and VIA 1 too), reads stay VIA (`MockingboardCard::slotRomWrite`; `$Cs40-$Cs4F` alone until 2026-09-12) | Same as the SSI263 row: the chip is an analog formant synth with no free reference |
| **MEGA Audio's Mockingboard** (`megaaudio`) | **L1, firmware-level** | The A/C card's 2×VIA + 2×AY with the MEGA Audio's FPGA 6522 as data of each VIA (`Via6522::Quirks`): T1 interrupt and reload a cycle late, a $0000 latch as $FFFF, IER bit 7 = 0, T2 = $00FF, IRA/IRB = $00 — the values mb-audit measured on one card (#9, 2023) | The FPGA is a black box: only what mb-audit and AppleWin #796 measured is modelled, and a firmware revision is not recorded |
| **MEGA Audio's four-DAC S.A.M.** (`megaaudio_sam`, `SamCard::Variant::MegaAudio`) | **L1, firmware-level** | Four of the S.A.M.'s DACs at `$C0n0-$C0n3`, each stamped on its CPU cycle; L/R/L/R as Drum8's author describes the card, `$C0n4-$C0nF` mirrored as his AppleWin fork does (DEV § S.A.M. ▸ The MEGA Audio's four DACs) | The FPGA is a black box and its programmer's reference is "by request": the mirror and the guide's "S.A.M. outputs only in right channel" are unsettled (F) |
| **A.L.F. Apple Music II / MC1** (`alf`, `AlfMusicCard` + `Sn76489.h` + `Sn76489Synth.h`) | **L1** | Three SN76489N at their chip clock (Q3, from the card's schematic), the latch/data protocol, 10-bit dividers, 2 dB attenuators, the 15-bit noise register; ports left/right/middle as the schematic and ALF's manual wire them (MAME's clock and port order are not followed); reads float (DEV § A.L.F.) | The chips' 32-clock load is a counted window, not a model of what the shared latch delivers to a busy chip (F); the analogue level is unmeasured |
| **Mountain Computer MusicSystem** (`mcms1` + `mcms2`, `MountainMusicSystem` + `MusicSystemAudio`) | **L1** | The register map, 8.8 pointers, a DMA fetch every 2 bus cycles at its own cycle, the double enable and the half-speed 6502, from the card's manual | The filter, the level and the interrupt pulse's length are unmeasured (F); no light pen (DEV § MusicSystem) |
| **Passport MIDI Interface** (`passportmidi`, `PassportMidiCard` + `Mc6840Ptm` + `Mc6850Acia`) | **L1** | Both chips from their Motorola data sheets: the 6840's three timers (16-bit and dual 8-bit, ÷8 prescaler) and the 6850's double-buffered transmitter, timed at phase 0 / 32 (about 31 900 baud), on MAME `a2midi`'s `$C0nX` map | The sound is the host's: a MIDI port or a `.mid`. The gates are grounded, the timer outputs not wired (no schematic); no MIDI IN ([DEV](../DEV.md#passport-midi-passportmidicard-mc6840ptm-mc6850acia)) |
| **SSI263 speech card** (`echoplus`, `EchoPlusCard`) | **L1 registers / H1 audio** | A generic card, no known product: an SSI263 behind `$Cs00-$Cs04`, sharing `Ssi263` with the Sound II variant | See the SSI263 row |
| **Liron 3.5"** (`liron`, `LironCard`) | **L2** | The **real** 4 KB BMOW/Yellowstone `roms/liron.rom` executes over a real `IWMDevice`, and boots its 3.5" over the SmartPort **bus** rather than a host shortcut | The UniDisk drive-side 65C02 runs downloaded routines only (`UniDiskProcessor`, `roms/unidisk.bin`); its block protocol is answered (`SmartPortBusDevice`) |
| **Apple II SCSI Card Rev C** (`scsi-revc`, `src/scsi/*`) | **L2** | The real 16 KB 341-0437-A executes over an NCR 5380 initiator and a SCSI-1 bus with REQ/ACK per byte; two block targets (ID 6, 5) | Targets answer at once: no spin-up or seek; REASSIGN BLOCKS is refused (key 5, ASC $20); no IIgs DMA |
| **ProFile**, **SuperDrive 800K GCR** (`ProFileCard`, `SuperDriveGcrCard`; `pom2_headless` only) | **L2** / **L1** | Apple's ROMs execute: the ProFile's over its handshake, the 341-0438-A on the card's own 65C02 over an IWM | No session record, no slot-manager entry; MFM not served: the SWIM's Error and FIFO registers read 0 |
| **TransWarp** (`transwarp`, `TranswarpCard`) | **H1** | The accelerator as a *policy*: `$C074` speed control, the `$F000` ROM-shadow window (`displaced_`, snapshotted since 2026-09-07) the slow windows and the board's 1 MHz cycles (`slowBusCycle`, 2027-01-01). No 65C02 at 3.6 MHz on its own clock domain | POM2 has one CPU core and one clock; a second clock domain is a much larger change than the observable behaviour justifies |
| **Apple II Workstation Card** (`workstation`, `WorkstationCard`) | **L0/L1** | A **second 65C02 running its real dumped firmware** over its own `Memory::ForeignBus` map, with its own RAM and a `Scc8530Device`; boots to its power-on self-test and configures the SCC | LocalTalk's physical layer has no peer to talk to — the card runs, the wire is absent |
| **4play** (`4play`, `FourPlayCard`) | **L1** | Lukazi's four-joystick card: the digital read register decode, no analogue path (there is none on the card) | — |
| **SNES MAX** (`snesmax`, `SnesMaxCard`) | **L1** | Two SNES pads behind a latch, a clock and two serial shifters, from the card's own schematic ([B], `SnesMaxCard.h`) and MAME's `snes_ctrl/joypad` protocol: a write latches (A0 = 0) or clocks (A0 = 1) at once, a read drives bits 7-6 at all sixteen offsets and the rest of the byte is the floating bus | — nothing below the shift registers is visible |
| **Zip Chip** (`zip_chip` setting, `ZipChip`) | **H1** | A CPU-socket accelerator as a *policy*, the TransWarp's shape: MAME `apple2e.cpp`'s Zip registers at `$C05A-$C05F` (the `$5A`×4 unlock, enable, slot/speaker slow-down mask, status reads) over the one CPU core. The //c Plus's built-in 4 MHz is this chip (`ZipChip.h`, line numbers pinned there to a MAME commit) | The cache is not modelled but for the `$C058-$C05F` write rule (`writeStaysInChip`) — one core, one clock |
| **FASTChip //e** (`fast_chip` setting, `FastChip`) | **H1** | The other socket accelerator: the `$C06A-$C06F` registers of a2heaven's *FASTChip IIe User's Guide* v0.06 pp. 22-25 (unlock, enable, slot speeds, the 40-step speed table, the configuration pair) | The slow-down *lengths* are the Zip Chip's — the manual names the settings and gives no times; the RamWorks / RamFactor emulations are not modelled; what the "indefinite synchronous sequence" does is inferred from the Zip manual (`FastChip.h`) |
| **Memory Expansion Card "Slinky"** (`slinky`, `SlinkyCard`) | **L2** | Port of MAME `a2memexp` (Apple half): the 20-bit auto-incrementing pointer and data port, 1 MB, and Apple's **real 341-0344A ROM** — which *is* the RAM-disk driver — executing from `$Cn00` and `$C800`. ROM-gated: without the dump the slot is left empty | Only the 1 MB population. Apple also sold 256, 512 and 768 KB; what the ROM expects of an absent bank is in `SlinkyCard.h` |
| **Porte Parole** (`porteparole`, `PorteParoleCard` + `Mea8000`) | **L1** | Ediciel's French speech card: A0-mirrored data/status and command registers, 4 MHz quartz, no ROM. Sébastien Pourcel's unmodified floating-point MEA8000 engine supplies synthesis, 12-clock REQ turnaround, resonator decay, noise and the analogue output profile. POM2 supplies CPU timing, host resampling and snapshots (DEV § Porte Parole) | Exact silicon noise, quantisation and analogue fidelity remain unmeasured; optional 2 KB memory is not modelled |
| **S.A.M.** (`sam`, `SamCard` + `Dac8Audio`) | **L1 — and complete** | Port of MAME `a2sam`: any `$C0nX` write drives an 8-bit DAC; the speech is S.A.M.'s own 6502 code, so every write is stamped with the exact CPU cycle it lands on and reconstructed by `Dac8Audio` | No ROM and nothing readable: the card's fidelity is its write timing |
| **Le Chat Mauve** (`LeChatMauveCard`, variants Féline / Adaptateur //c / Eve / RVB Graph / Video-7) | **L1** | One catalog key, five variants by `chatmauve_variant` (`LeChatMauveCard.h:27-61`; `docs/chatmauve_plan.md`, P0–P2 landed). **RVB Graph** (II/II+): its manual's full programming model — control register `$C0F0+S+U+K` (text colour, dotted / four-colour, register lock), eight colour registers `$C70F-$C73F − Bn`. Patent 2-bit mode latch (AN3 clocks 80COL). **Féline / //c**: LCM HGR (2-bit cell + 3-bit window) and mixed DHGR (per-byte 560/140 mux, colour cell *cut* / last BW dot *repeated*) == AppleWin `RGBMonitor.cpp`, pinned `chatmauve_dot_rules`. **Eve**: eight switches at the sixteen addresses `$C0B0-$C0BF`, CPREG auto-write into aux (`Memory::setAuxShadow`), table IX-1 from Purplesoft's own `& GR` tables, TXT16 (hi = background), TXTGREEN. **Video-7**: the four patent DHGR modes including 160 chunky. The cards are combinational on the 14 MHz stream; since 2026-09-02 the mode latch beam-races (each band painted with the latch of its own moment, pinned `chatmauve_latch_split`), the rest of the card state is still sampled **per frame** | Not a dot tap. The Eve's pixel rules are those of its PLS100, the card's colour decoder (fuse map read with inferred pin roles, wiring partly traced on the board photos; `chatmauve_dot_rules` § 5), applied per mode, not evaluated per dot on a tap. Mid-line `$C0Bx` and the in-cell dot position land at the frame (P6). //c adapter infers 80COL from VID7M/LDPS; POM2 reads the switch (P5). RVB Graph: control and colour registers modelled from its manual (P4 done 2026-10-20) |

## The interesting cases

### The mouse card is POM2's own controlled experiment

POM2 ships **both** implementations of the same card, selectable in Slot
Config: `mouse` (L0, M68705 program ROM executing) and `mouseaw` (H1, MCU replaced
by a C++ state machine). They share the slot EPROM, the `SlotPeripheral`
plumbing and the `setHostMouse(rawX, rawY, button)` entry point. The only
difference is where the cut is made.

That makes the trade-off measurable rather than theoretical:

- The L0 path **decodes real quadrature edges** — at most one edge per axis per
  MCU PortB read, matching MAME's `m_last`/`m_count`. Fast host motion is
  therefore rate-limited exactly as the real hardware limits it.
- The H1 path **copies the host delta** into the HLE'd MCU's `iX/iY` (see
  `CHANGELOG.md`), so it never drops motion — and needs a
  compensating absolute closed-loop cursor sync in `MainWindow` that the L0
  path does not need at all (the plug-time `setCpu`/`setMemory` injections live in `MainWindow_SlotConfig.cpp`; the closed-loop cursor sync is `MouseSync.h`).

The HLE variant is *smoother* and *less correct*. It exists for one reason: the
`mouse_341-0269.bin` MCU dump is not always available, and a user with only the
slot EPROM should still get a working mouse. That is the whole HLE bargain in
one card.

### Uthernet II: HLE-looking, but actually faithful

The W5100 is **not a NIC** — it is a TCP/IP offload engine. The guest never
builds an IP header or runs a retransmit timer; it writes an address and a port
into registers, issues `CONNECT`, and pushes payload at a ring buffer. Mapping
that onto host BSD sockets is not a shortcut *around* the hardware, it is a
transcription *of* the hardware (`W5100Device.h`, "Why this is NOT a
packet-level model").

The payoff is concrete: the Uthernet II needs **no Ethernet backend at all**.
Period IRC, telnet and FTP clients work on any machine without privileges or
libslirp. Contrast the Uthernet I, whose CS8900A really is a packet-level NIC
and therefore really does need a transport — libslirp, or POM2's built-in
network on a build without it.

**Lesson**: "this looks like HLE" is sometimes just "this chip's own
abstraction level is high". Judge the boundary against the datasheet, not
against intuition.

### Le Chat Mauve: L1 from the patent, the measurements and the PLA's rules

The cards are combinational logic on the motherboard's 14 MHz video stream
plus a two-bit latch and, on the Eve, a PLS100. True L0 would evaluate that
PLA per dot on a tap of `VID7M` / `LDPS` / `AN3` / `~80COL`. POM2 is not
there yet (`docs/chatmauve_plan.md` P6). What landed in P0–P2 is the
**L1 cut that the software actually talks to**:

- The latch is the patent's shift register, as a register state machine.
- The Féline / //c pixel rules are AppleWin's, themselves validated on a
  real //c adapter — mixed DHGR cut/repeat, LCM HGR 2-bit cell + 3-bit
  window — pinned against ports of those functions, not against a sentence.
- The Eve's eight switches (sixteen addresses) and CPREG are the manual's chapter IX, with
  table IX-1 read out of Purplesoft's own `& GR` tables (the scan's "HR3
  alone" for BW560 was a misread; the code says HR2+HR3). CPREG's
  auto-write is a `Memory` hook, not a video rule: the card spies on MAIN
  writes and deposits colour in AUX behind the 6502's back. That is LLE of
  a side-effect, and it is how `PRINT` in colour actually works.

The remaining seams (the latch at power-on and on the Eve, per-frame
card state, inferred 80COL on the //c adapter) are listed below. They are
the difference between "Extasie and Purplesoft work" and "the Eve *is* its
PLA". AppleWin is the only other emulator that models the Féline this
closely; its Eve is still a placeholder (`$C0Bx` never decoded). The
boundary POM2 chose is the one the maker's software crosses.

### Storage is where the split is sharpest

The same emulator holds both extremes, roughly one slot apart:

- **Disk II** — L0. Real P6 LSS PROM, flux transitions, per-drive angular
  position, sync-FF resync. Protected WOZ images with weak bits work because
  nothing is abstracted away.
- **HDV card** — H1. A hand-assembled ROM and an invented 4-register port that
  `memcpy`s 512-byte blocks. No GCR, no flux, no ATA.

Both are correct choices. The 5.25" corpus is *full* of copy protection that
reads the bitstream directly, so anything above L0 loses titles. The ProDOS
block corpus has no protection worth the name and no bundled firmware dump, so
H1 costs nothing observable and buys direct `.hdv`/`.2mg` mounting that MAME
(CHD/raw only) does not offer.

`CffaCard` was then added *beside* the HDV card rather than replacing it — the
L2 option, for users who want real firmware. Both implement
`pom2::ProDOSBlockCard` so the Library, disk-turbo and persistence target them
uniformly. **Offering both levels is a legitimate outcome**, not a failure to
decide.

### The synthetic-ROM family

`ProDOSHardDiskCard`, `PrinterCard`, `SmartPortCard` (partly), `ClockCard`
(fallback) and `SuperSerialCard` (fallback, since its real EPROM landed) all
hand-assemble 6502 into a slot ROM. This is
POM2's house style for H1, and it has a consistent shape:

1. Satisfy the **detection contract** first — the JSR dispatch trio
   `$Cn01/03/05 = $20/$00/$03`, `$Cn07` device class, the Pascal 1.1 signature
   at `$Cn05/07/0B/0C`. Get this wrong and the guest's scanner misclassifies the
   card (the `$3C` vs `$01` bug made the //c treat slot 5 as a second Disk II).
2. Expose a **documented, minimal register protocol** on `$C08n+slot×16`, written
   down in the header next to the code that implements it.
3. **Pin it with a smoke test** that drives the ROM from a real CPU, not just
   the C++ API — `printer_card_smoke` runs an actual `PR#1` + three COUT writes.

Step 3 is what keeps HLE honest here: the test executes guest code through the
synthetic firmware, so the contract is verified from the guest's side of the
boundary.

### The day the HLE stub met the memory system

The 2026-08-30 //c dig is the sharpest lesson this document owns, so it gets
told in full. Setup: the armed `$C500` stub (H1) under the most demanding real
guest there is — the ProDOS 8 2.4.3 kernel — on the most hostile memory map —
the //c's forced INTCXROM. Three defects were stacked, each masking the next,
and only the first was host-side:

1. **The stub's own `$C800` bank was invisible.** The //c hole covered
   `$C100-$C7FF` only, but the stub's driver JSRs into `$CD00`/`$CE00` — its
   expansion bank. The 6502 executed the //c's *internal* ROM as if it were
   the SmartPort handler. Lesson: **an HLE ROM's footprint is not just its
   slot page.** If the synthetic firmware follows the real firmware's
   architecture (and it should — see the `BIT $CFFF` below), the machine
   model must serve every region that architecture touches.

2. **The root cause: a missing `BIT $CFFF`.** The stub's SmartPort entry
   (`$Cn0D`) opened with the real Liron's `BIT $CFFF` dance; its ProDOS entry
   (`$Cn0A → $Cn50`) did not. The kernel calls that entry *after* using the
   80-column firmware — which latches INTC8ROM on every `$C3xx` pass. With
   the internal window locked, the driver's own subroutines executed internal
   ROM again; the kernel's //c port scan wandered, its `$FExx` config block
   described one device, the `$EE82` installer transcribed one entry, and the
   first MLI call of the loaded program died in `RESTART SYSTEM-$0A` — the
   `$E1C2` dispatch hunting the boot unit in an empty table, three layers and
   forty thousand instructions away from the cause.

   The service contract was **perfect** the whole time: every register
   answered right, the STATUS response was verified byte-for-byte in the
   caller's buffer. What was violated was the machine's **bus etiquette** —
   the claim/release discipline of the shared expansion window. That
   discipline is an LLE property, and HLE firmware living on a real bus has
   to speak it. *An HLE boundary is not a permission slip to ignore the
   contracts below it; it only changes which side of the boundary does the
   work.*

3. **The detection story vindicates the doctrine below.** The pinned smoke
   test poked the card's registers from C++ and stayed green throughout —
   the classic API-side test that "passes either way". The defect only
   became visible to a harness that **executes the boot from the guest's
   side**: force `PC = $C500` on a real `M6502` + `Memory`, run, and assert
   block 0 lands at `$0800`. That harness (plus write-watchpoints on the
   kernel's tables and a PC-ring tracer, kept in the pinned test behind
   `POM2_TRACE_HDV`) walked the causal chain link by link. The doc said it
   before the bug proved it: *a test that exercises the firmware from the
   guest's side is the only kind that can tell.*

The fix itself is three bytes of 6502 (`BIT $CFFF` first thing in the driver,
paid for by turning the dispatch's `CMP #$00` into a direct `BEQ` and
reclaiming a pad byte) plus one honest new heuristic in Memory —
`iicCardWindow_` — whose price is listed in the seams table below.

## Where the HLE seams show

Every one of these is documented in-repo. They are the price list.

| Seam | Consequence |
|---|---|
| HDV boot signature | `$Cn07=$3C` since 2026-10-16, so the II+ and unenhanced IIe four-byte autostart scan accepts it, as does the enhanced IIe scan. The old `$01` limitation is resolved (`hdv_boot_scan`). The original Apple II ROM has no disk autostart. |
| HDV / SmartPort synthetic block model | The `hdv`, `smartport35` and CFFA3000 cards run POM2's own firmware, not a card's ROM; multi-partition CFFA3000 images unsupported. The CFFA 2.0 (`cffa`) and the Apple II SCSI Card Rev C (`scsi-revc`) run their real firmware (L2 above) |
| //c on-board SmartPort "armed" gate | On the 16 KB //c fallback, persisted SmartPort media does **not** auto-reboot: the stub stays hidden during the ROM's own autostart. The 32 KB //c and //c+ instead scan the external SmartPort bus with their real firmware. And while armed, the stub **shadows the //c's internal `$C5xx` firmware** for the whole session — a program calling the internal port-5 serial/AppleTalk entries would reach the stub instead |
| `iicCardWindow_` execution-flow heuristic | The stub's `$C800` bank is served only while the flow "came from" the stub's page (opened by a `$C5xx` fetch, closed by any foreign `$C0xx` access). An interrupt handler touching soft switches in the middle of a driver call would close the window under the running driver — no IRQ source is armed in the supported //c flows, but the risk is asserted, not emergent |
| `SmartPortCard` CONTROL calls | Codes 0 (reset; a real UniDisk does not answer it, nor does a Liron bay) and 4 (EJECT) work; any other control code returns `$21`; extended `$4x` calls return `$01` (Liron `$CC5B`) (`SmartPortCard.cpp`, case `0x04` of the SmartPort dispatch) |
| Grappler `/STROBE` collapsed | The 7-clock pulse timer is invisible; anything timing the strobe would see zero width |
| ~~`PrinterCard` Pascal block absent~~ | Closed 2026-09-29: `printer` and the Grappler+ stub carry a real `$Cn0D-$Cn10` entry table (PINIT/PREAD/PWRITE/PSTATUS, `PascalPrinterRom.h`) and class `$10`, so Pascal printer drivers bind |
| `MouseCardAppleWin` delta copy | No quadrature rate limit; needs a compensating cursor sync the L0 card does not |
| SSI263 phoneme blob (default voice only without `roms/ssi263a.bin`) | Arbitrary formant/filter sweeps outside the 62-phoneme set are not reproducible; the chip model (default with the ROM) and the opt-in formant voice follow them |
| ImageWriter character ROMs | Not chip dumps: the dot patterns Apple **published** in the ImageWriter/II Technical Reference Appendix C, transcribed by mikedaley/web-a2e (MIT) and re-generated into `src/ImageWriterRom.h`. Same provenance class as the SSI263 blob — the transcription is MIT, the typeface design is Apple's. A dump of the ImageWriter I's ROM exists: compared on 2026-12-30, five widths corrected from it, some twenty glyphs a dot or a column off left as published. Codes outside the tables fall back to POM2's bundled CP437 font |
| `ClockCard` synthetic ROM | No `$C800` driver load for tools that pull the driver off the card |
| Uthernet II `LISTEN` local host mapping | With `uthernet_allow_loopback`, desktop sockets accept TCP on `127.0.0.1:Sn_PORT`; privileged/POM2 ports stay fenced. LAN binding and libslirp port forwarding are not implemented. |
| FujiNet relay: **absent or slow peer** | Relayed calls fail immediately on a closed transport; controller device-count status and the enabled built-in `N:` are local. A connected but silent peer consumes the call budget: 250 ms by default, configurable from 50–5000 ms, with a five-second budget for remote operations and mounted-image block I/O, and six seconds for the peer's own N: device. Three consecutive unanswered calls drop the peer. The guest receives an error; the boot path can continue the slot scan. |
| FujiNet relay: **rewind does not rewind** | The peer's clock never moves backwards. Blocks it wrote stay written, HTTP requests stay made; the card only resynchronises its sequence number on snapshot load |
| FujiNet relay: not on //c-class | Forced INTCXROM masks slot ROM; the real //c wires FujiNet to the disk port instead, which needs the on-board `$C500` path |
| `bootFromSlot` | **`Host`** in the live Abstraction Levels panel ("Host-side, off-axis"): ordinarily cold boot + forced `PC=$Cn00` after validating the JSR trio. On a //c+ with an answering external SmartPort device, slot 5 instead performs a hard reset so the real firmware's reset scan finds it. |
| Chat Mauve per-frame card state | The card is combinational on the 14 MHz stream. The mode latch beam-races since 2026-09-02 (a mid-frame `$C05E/F` splits the frame into bands, `chatmauve_latch_split`); the Eve's `$C0Bx` switches, the in-cell dot position and the palette are still sampled **once per frame** — a mid-line `$C0Bx` (DIX) lands at the frame, not the dot — plan P6 |
| Chat Mauve Eve decoder vs its PLA | POM2 draws what the PLS100's terms give for the eight HR values ([B] fuse map + board photos; pin roles inferred, wiring partly traced; plan § 3.5.1). Open: whether HRBW keeps the half-dot shift of a bit-7 byte (the dot is gated after the PLA), and how the patent latch acts on the Eve |
| Chat Mauve //c adapter 80COL | The adapter has no 80COL line and must infer it, from LDPS probably; POM2 reads the switch. The Féline has no 80COL contact either ([A] board photos, plan § 1). Prince of Persia's title dropping to mono after the first attract loop is a real-box quirk that does not reproduce (P5) |
| Chat Mauve RVB Graph | Complete from its manual since 2026-10-20 (control register, eight colour registers, dotted / four-colour, K lock). What the manual leaves open comes from its patent FR 2 509 560 (2026-11-28, 2026-12-25): a single 0 between two lit dots is filled, `$C740-$C7FF` mirrors the registers, a read of `$C0Fx` / `$C7xx` latches ([A] board photo: no R/W trace). Open: S1-S3 re-latched on video edges, the registers' power-on contents, DHGR on a //e ([chatmauve_plan § 3.6](chatmauve_plan.md#36-the-rvb-graph-ii--ii)) |

And the mirror-image failure, worth keeping in view: **half an LLE hangs**.
The //c+ IWM 3.5" path used to be the exhibit — IWM L0 present, Sony boot
never reached a disk because the shifter ran on the CPU clock, too coarse
for a 2.02-cycle cell. That one closed on 2026-09-01 (`iicplus_boot35`:
IWM on its own 7.16 MHz ticks). What is still half-an-LLE is the UniDisk
drive-side 65C02: it runs downloaded routines (`UniDiskProcessor`), while
`SmartPortBusDevice` answers its block **protocol** (H2), and both the Liron ROM and the 32 KB //c's
`$C500` boot through it. The 2026-08-30 case study still applies to every
HLE that lives on a real bus: **an HLE only works once it is actually
complete — including the bus etiquette.**

## The decision rule POM2 actually follows

Read off the codebase rather than declared in advance, the policy is:

1. **Is there a public ROM/firmware dump?** If no → HLE, full stop. This is the
   binding constraint far more often than difficulty: `SmartPortCard` (Liron ROM
   was undumped when written), `PrinterCard` (no PROM), `SuperSerialCard`
   firmware and `ClockCard` ROM (both moved to L2 once their dumps were in
   the tree), `MouseCardAppleWin` (user may lack the MCU dump).
2. **Does MAME (or AppleWin) model the chip?** If no, POM2 does not invent an
   LLE model from scratch — it ports the best available behavioural reference
   and says so: SSI263 (AppleWin; MAME has only `ssi263hle.cpp`, a stand-in on
   the Votrax SC-01A that its own header calls "completely wrong", @ mame0289),
   W5100 (AppleWin; none found in MAME @ mame0289).
3. **Does the corpus depend on sub-protocol behaviour?** 5.25" copy protection
   reads raw bitstreams → L0 mandatory. ProDOS block I/O does not → H1 is free.
4. **Is there anything on the bus at all?** If the function lives past the
   connector (printer output, drive acoustics, PDF export) → H2 without
   apology.
5. **Whatever the level, write the contract down and pin it.** Every HLE
   subsystem in the master table has its register protocol in the header and at
   least one smoke test under `tests/`. That is what makes an HLE decision
   auditable later instead of load-bearing folklore.

Corollary, visible in the CFFA/HDV pair and the mouse pair: **when both levels
have real users, ship both** behind a common interface. It costs one abstraction
(`ProDOSBlockCard`, `SlotPeripheral`) and removes the need to guess.

## Candidates to move down the stack

Ordered by how much the gate has changed since the original decision.

| Candidate | Current | Target | Gate |
|---|---|---|---|
| **Liron / UniDisk 3.5** | ~~H1~~ **L2 — controller half done** | L0 | The dump is catalogued: `roms/liron.rom` (BMOW/Yellowstone `LIRONALL.bin`, 4 KB), fetched like every dump, is loaded by `SmartPortCard::loadLironRom`, so the slot page and `$C800` bank are the real firmware; and the separate `liron` card (`LironCard`) runs that ROM over a real `IWMDevice` in its slot, booting over the SmartPort bus. The UniDisk's drive-side 65C02 runs for CONTROL $05-$07 since 2026-12-11 (`UniDiskProcessor`); blocks stay at the protocol level (`SmartPortBusDevice`) |
| **SSC firmware** | ~~H1 synthetic ROM~~ | **L2 — done** (2026-09-26) | `roms/ssc_341-0065-a.bin` is fetched into `roms/` and `SlotCardFactory` loads it into `SuperSerialCard::loadFirmware`; the hand-assembled page is the fallback. `ssc_firmware` exercises the real path; `rom_path_taken` also requires the SSC firmware path on a complete checkout (see below) |
| **ClockCard slot ROM** | ~~H1 fallback~~ | **L2 — done** | The dump is fetched into `roms/` and loads from the ctor. `clock_card_smoke` tolerates absence for isolated use, while `rom_path_taken` requires the real EPROM on a complete checkout |
| **Echo+ TMS5220C** | L1 | Hardware validation | FIFO/LPC and VIA/AY audio are implemented; independent card captures and analog output calibration remain open |
| **CFFA CHD backing** | L2 (raw LBA) | Not scheduled | CHD is not implemented; the standing scope decision closes this extension as out of scope, rather than promising a phase 2 |
| **Display per-scanline incremental** | L1 beam-raced | L0 | Would remove the full-page fallback for a one-way page flip in a frame the video write log cannot describe |
| **Composite analog IIR** | L1 (1-bit + FIR) | L1+ | Marked academic in TODO, *5–10 d* |
| **SSI263 formant synth** — shipped as the opt-in `ssi263_voice=formant` (2026-11-06); what remains is validation | H1 audio | L1 | No VALIDATED reference exists: MAME's `ssi263hle.cpp` is a self-declared-wrong Votrax SC-01A stand-in, and Casso's register-driven formant synthesiser (MIT, `CassoEmuCore/Devices/Ssi263.cpp` @ 2d899adf) is hand-tuned against a recording that is not in its repository. Still original DSP work, with Casso's ROM-table read as a starting point |
| **Le Chat Mauve Eve decoder + video tap** | L1 (registers + measured pixel rules; mode latch beam-raced) | L0 combinational on a 14 MHz tap | Plan P3 is done: the decoded PLS100 is the colour decoder and POM2 follows its terms per mode; L0 would evaluate it per dot. P6 (the rest of the mid-line switches land at the dot) is open. P5 inferred-80COL on the //c adapter is optional. P4 (RVB Graph, from its manual) is done since 2026-10-20 |

### Keeping a level once you have it

Reaching L is a one-off cost; **staying** at L is a standing one, and POM2 has a
structural hole here worth naming.

Several ROM-driven L paths in the table can degrade to a lower level when
their dump is absent: Disk II can use the legacy 32-cycle nibble gate without
`diskii_p6.rom` when no WOZ is mounted; a WOZ then runs POM2's own
sequencer (`ownSequencerStep`). The mouse falls back from L0 to the H1 `mouseaw`, `ClockCard`
falls back to its synthetic ROM, `GrapplerCard` to `buildStubRom()`,
`SuperSerialCard` to its hand-assembled page. (The Grappler 1981, the PIC, the
Videoterm and the Workstation Card refuse instead: no dump, empty slot.) That is
correct product behaviour — the user still gets a working machine. But it means
**the L path can stop being exercised without anything failing**.

CI does not cover the gap either: several dumps are fetched into `roms/` by
`tools/fetch_test_media.py` (none is git-tracked) and used by tests (`diskii_p6.rom`, the mouse ROMs, `liron.rom`,
`grappler_plus.bin`, the ThunderClock EPROM), but the real guard in the
ctest gate was that tests **SKIP rather than fail** when a dump is
absent (e.g. `tests/mouse_card_axis_parity_test.cpp`) — so nothing
asserts the real-ROM path is taken, and exactly the paths that define the L
levels can degrade unnoticed. `clock_card_smoke` is explicit about this ("the
ctor loads the dump *when the user has it*").

Two cheap mitigations named when the hole was written down; both have
landed:

- The Abstraction Levels panel reports **degraded** rather than merely
  *missing* — "running the synthetic ROM" is a different state from "card
  unavailable" — and since 2026-09-17 so does ROM Status ("missing —
  degraded" / "card unavailable" / "not used", from
  `RomCatalogEntry::effect`).
- `rom_path_taken` (`ctest -L rom`, 2026-09-17) asserts the real-ROM path is
  taken for the ROM-driven cards it lists (Disk II, ThunderClock, Grappler+,
  both mice, SmartPort / Liron, Workstation, CFFA, TransWarp, SSC, Grappler
  1981, PIC and Videx Videoterm), with the
  per-user data dir sandboxed; and CI now fails on any skipped test
  (`tools/check_ctest_skips.sh`), so the SKIP-when-absent tests below can no
  longer go quiet on a complete checkout.

The pattern to copy is `mouse_card_axis_parity_test`: it boots **both** real
ROMs on a full `M6502` + `Memory` and drives ProDOS `InitMouse/SetMouse/
ReadMouse`. A test that exercises the firmware from the guest's side is the only
kind that can tell L0 from H1 — a C++-API test passes either way.

That doctrine stopped being theoretical on 2026-08-30: the //c SmartPort smoke
had poked the stub's registers for weeks and stayed green while the *executed*
boot path was broken at two different layers (see the case study). The test now
also forces `PC = $C500` on a real CPU and asserts block 0 lands — and keeps
the full dissection harness (PC-ring tracer, table watchpoints) armed behind
`POM2_TRACE_HDV` for the next dig.

Explicitly **not** moving: `ImageWriter` (nothing to emulate), `PrinterCard`
(no PROM), `ProDOSHardDiskCard` (H1 *is* the feature — direct `.hdv`/`.2mg`
mounting). The Apple II SCSI Card Rev C, once on this list, runs its own
firmware since 2026-12-11.

## Orthogonal: host-side machinery

These are neither LLE nor HLE — they have no hardware referent at all, and
should not be judged on this axis. Listed so the taxonomy is exhaustive:

- **Rewind / snapshot** (`RewindBuffer`, `MachineSnapshot`) — keyframes + XOR
  deltas at frame boundaries. Notable for how much *hardware* state it has to
  reach into to stay coherent: VIA + AY + SSI263 so music and speech survive a
  rewind, `DiskIICard` nibble track buffers so disk writes are undone.
- **Host pacing (speed menu, slow motion, MAX, pause) and disk turbo
  (~60× while a drive streams)** — no hardware referent: host pacing scales
  the time of the whole emulated machine together, invisibly to the guest
  ([DEV § Clock & threading](../DEV.md#clock--threading), the host-pacing
  law; an accelerator, by contrast, is machine state), and disk turbo is a
  transient budget override the device clocks never see. This is precisely
  why the codebase mandates `emuCycles` stamping everywhere: turbo
  collapses wall-clock gaps to zero across an audio-buffer tick, so any device
  that reasoned in wall-clock would break.
- **AI Control HTTP API** (`AiControlServer`, `127.0.0.1:6503`) — out-of-band
  agent channel.
- **CRT effect stack, 3D voxel view, HGR/DHGR Paint editor** — presentation and
  authoring layers above the framebuffer.
- **Kiosk mode, CLI, profiles** — host-side orchestration.
- **Media persistence** — block-image autosave (`BlockWriteBackExecutor`,
  2026-09-10) and floppy autosave (`MediaAutosave.h` + the runtime's
  `mediaCommitExecutor()`, 2026-09-19): a mounted image reaches its host file
  ~1 s after the drive goes quiet, with no eject. Nothing guest-visible; the
  real drive simply *was* its medium.
- **Media sources** — TNFS fetch into a local cache (`TnfsClient`,
  `TnfsMedia`) and the BMOW Floppy Emu's SD-card explorer / favourites model
  (`FloppyEmuDevice`), which routes mounts into the existing drive cards
  rather than emulating a device of its own.

---

*Cross-references: [parity dashboard](audits/emulation-parity.md#mame--pom2-parity-dashboard) for
fidelity-per-subsystem, [`DEV.md`](../DEV.md) for the per-subsystem deep dives
cited throughout, [`docs/chatmauve_plan.md`](chatmauve_plan.md) for the RGB
cards' silicon vs the P0–P2 cut, [`docs/test_corpus.md`](test_corpus.md) for
the software that exercises the low-level paths (DIX first; Purplesoft /
Extasie for Chat Mauve).*
