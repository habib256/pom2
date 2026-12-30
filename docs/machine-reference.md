# Machine reference

Memory map, profiles and default slots, resets and keys, command line.

## Memory map

```
$0000-$00FF  Zero page
$0100-$01FF  Stack
$0200-$03FF  Input buffer / user
$0400-$07FF  Text page 1 / Lo-res page 1 (interleaved row layout)
$0800-$0BFF  Text page 2 / Lo-res page 2
$0C00-$1FFF  User RAM
$2000-$3FFF  Hi-res page 1
$4000-$5FFF  Hi-res page 2
$6000-$BFFF  User RAM
$C000        Keyboard latch (low 7 = key, high = strobe)
$C000-$C00F  IIe paging (80STORE/RAMRD/RAMWRT/INTCXROM/ALTZP/SLOTC3ROM/
             80COL/ALTCHAR — ignored on II+)
$C010        Clear keyboard strobe
$C011/$C012  IIe language-card status (bank 2 on / RAM read on)
$C013-$C018  IIe paging status reads (bit 7 = on); //c: $C015/$C017 are
             the mouse X0/Y0 interrupt flags
$C019        IIe vertical blanking (bit 7 = 0 in VBL); //c: VBL interrupt flag
$C01A-$C01D  IIe RDTEXT / RDMIXED / RDPAGE2 / RDHIRES
$C01E/$C01F  IIe RDALTCHAR / RD80COL
$C028        //c ROMBANK toggle (decoded across $C020-$C02F on any
             //c-class ROM; alt-firmware reads further require
             `IIcClassProfile::hasAltBank_`). Cassette on II/II+/IIe.
$C030-$C03F  Speaker toggle (any access)
$C040-$C04F  Utility strobe (II/II+/IIe); //c: $C040-$C043 read RDXYMSK / RDVBLMSK /
             RDX0EDGE / RDY0EDGE
$C050-$C057  Display mode pairs (text/gfx, mixed, page 1/2, lo/hi-res)
$C058/$C059  AN0 off/on (`DisplayState::an0`) — with TEXT on, a Videx
             Videoterm's 80 columns replace the Apple's picture
$C05E/$C05F  IIe DHGR enable/disable (AN3 pulses → Le Chat Mauve FIFO)
$C058-$C05F  //c with IOUDIS off: mouse / VBL interrupt switches instead;
             with IOUDIS on, all eight move DHGR (even on, odd off)
$C060        Cassette input; //c: 80/40 switch (bit 7 = 1 at 40)
$C061-$C063  Push-buttons (negative when pressed; $C063 floats high with
             no third button fitted)
$C064-$C067  Paddle inputs (negative while the timer runs); //c: $C066/$C067
             are the mouse X1/Y1 direction bits
$C070        Paddle reset latch (mirrored $C070-$C07F); //c: any access
             also acknowledges the VBL interrupt
$C071/3/5/7  RamWorks III aux-bank select (write `data & 0x7F`)
$C078-$C07D  //c mirrors of $C07E/F, //c-class only: a write SETs IOUDIS
             (even) or CLRs it (odd); a read gives RDIOUDIS (even) or
             RDDHIRES (odd)
$C07E/$C07F  IOUDIS SET/CLR (writes effective on //c/c+ only). The
             RDIOUDIS *read* at $C07E is likewise //c-class only
             (a //e reads the bare floating bus: measured on real
             ones, against Apple's own IIe manual; Memory.cpp)
             and carries the floating bus in bits 0-6
$C080-$C08F  Language card switches
$C0A8-$C0AB  SSC ACIA with an SSC in slot 2 (the //c modem port;
             $C098-$C09B for its printer port in slot 1)
$C0C0        ThunderClock+ uPD1990AC bit-bang with `clock` in slot 4
             (not the default — slot 4 holds the mouse)
$C0E0-$C0EF  Disk II soft switches (slot 6 — $C0EC=Q6L, $C0ED=Q6H)
$C0(8+s)X    Per-slot device select (e.g. Phasor mode soft-switch
             $C0(8+s)0..F when a Phasor sits in slot s; a whole
             CS8900A when an Uthernet I sits there; the W5100's
             4-register indirect window — mode / addr-hi / addr-lo /
             data — repeated 4× when it's an Uthernet II)
$C100-$C5FF  Slot ROMs (or IIe internal I/O ROM when INTCXROM=on).
             When MockingboardCard SoundII is in slot s, writes with
             address bit A6 set ($Cs40-$Cs7F, $CsC0-$CsFF) also land
             in the SSI263 (reads stay VIA); when
             EchoPlusCard is in slot s, $Cs00-$Cs04 routes to its
             SSI263.
$C300-$C3FF  IIe 80-col firmware (internal when SLOTC3ROM=off)
$C400-$C4FF  Slot 4 ROM — defaults to the AppleWin-HLE Mouse Card
             (`mouseaw`); the ProDOS clock card lives here only when
             the user plugs `clock` into slot 4
$C600-$C6FF  Disk II boot PROM (341-0027-A from roms/disk2.rom; without
             it POM2's own, DiskIIBootRom.h — boots DOS 3.3 and ProDOS)
$C700-$C7FF  Slot 7 ROM — `chatmauve` is the fresh-install default on
             every slotted profile, and the //c PAL forces it (a
             plain //c / //c+ starts without it: own key
             `iic_rgb_adapter`); the CLI still
             prefers slot 7 for FujiNet / the HDV auto-plug when the
             user has freed it
$C800-$CFFF  Expansion ROM window: the owning card's, or the IIe internal ROM
             (INTCXROM, or INTC8ROM after a $C3XX access); $CFFF releases it
$D000-$F7FF  Applesoft BASIC ROM
$F800-$FFFF  Monitor ROM + 6502 vectors ($FFFA-$FFFF)
```

**An unclaimed slot read returns the floating bus, not `$FF`** — `$C080-$C0FF`,
`$C100-$C7FF` and `$C800-$CFFF` ([B] Sather UtA IIe p. 5-40, page image, for
`$C08X`, `$C090-$C7FF` and `$CFFF`; [A] by report for `$C800-$CFFE`: a real enhanced //e, photo in MAME PR #16814).
`Memory` installs the source (`SlotBus::setFloatingBusSource`); a **standalone**
`SlotBus` with no source keeps `$FF`, which is what several harnesses rely on.
`$C800` is **first**-one-wins, and only a card that **takes** it claims it —
`SlotPeripheral::takesC800()` (MAME `a2bus.h:136` @ mame0289 `take_c800()`, default
**false**; `apple2e.cpp:2928 @ mame0289` gates the claim on it). A populated slot is not
enough: a card with no expansion ROM (Disk II, Mockingboard, mouse, 4play, Le
Chat Mauve) must not latch the window and starve the card that serves it — on
the fresh-install map the //e autostart scans `$C700` first and used to hand
slot 7 a window slot 5's SmartPort ROM needed. The overriding cards are:
`LironCard`, `WorkstationCard`, `CffaCard`, `SmartPortCard`,
`VidexVideotermCard`, `VidexUltratermCard`, `SuperSerialCard`,
`AppleScsiCard`, `ProFileCard` and `SuperDriveGcrCard` return true
(**fifteen** classes override `takesC800()` in all — `Cffa3000Card` inherits
`SmartPortCard`'s); `ClockCard`,
`GrapplerCard`, `GrapplerClassicCard` and `SlinkyCard` only while their
expansion ROM is loaded, and the cards built on `MegaAudioSlot` (the MEGA
Audio's Mockingboard and DACs, the A.L.F.) only while a panel ROM is installed (`SuperSerialCard` claims for parity
with `a2ssc.cpp:50` @ mame0289, and serves Apple's EPROM there when
`roms/ssc_341-0065-a.bin` is present — `$FF` without it). Released at `$CFFF`,
and RESET keeps the claim — the latch Apple recommends has no RESET input
([B] Apple II Reference Manual 1979, p. 85, Fig. 8, page image). **Both are per-card facts**, read
off each schematic (`SlotPeripheral::releasesC800At` / `releasesC800OnReset`):
the Super Serial Card lets go on any `$CFxx` and on RESET, the two Grapplers
on `$CFF0-$CFFF`, the Liron on `$CFFE-$CFFF` and on RESET, the CFFA 2.0 on
`$CFEF` as well as `$CFFF`, the Videoterm on `$CE00-$CFFF`, the UltraTerm on `$CFE0-$CFFF`, the ThunderClock
Plus on `$CC00-$CFFF` and on RESET. A card nobody read keeps the default. Pinned
`c800_release`; table in DEV § Super Serial Card.

In IIe mode the same map applies but most of `$0000-$BFFF` can route to aux 64 KB under paging switches — see table at top of `Memory.h`.

## System profiles

| Profile | CPU | iieMode | Main ROM probes | Built-in slots (locked in UI) |
|---|---|---|---|---|
| Apple ][ Original (1977)  | NMOS  | off | `apple2o.rom`, `apple2.rom` | — |
| Apple ][+ (1979)          | NMOS  | off | `apple2p.rom`, `apple2.rom` | — |
| Apple //e Unenh. (1983)   | NMOS  | on  | `apple2e_unenh.rom`, `342-0135-b.64.rom`, `apple2e.rom` | — (AUX = ext80) |
| Apple //e Unenh. PAL (50 Hz) | NMOS | on  | `apple2e_unenh.rom`, `342-0135-b.64.rom`, `apple2e.rom` | — (AUX = ext80) · **PAL timing** — the French Touch 6502-only corpus machine (OLDSKOOL: `LSR abs,X` = 7 cycles NMOS / 6 CMOS, rasters drift on a 65C02) |
| Apple //e Enh. (1985)     | 65C02 | on  | `apple2e.rom` | — (AUX = ext80) |
| Apple //c (1984)          | 65C02 | on  | `apple2c-32Kv0.rom`, `apple2c-16K.rom`, `3420033a.256` | sl1 SSC (printer port) · sl2 SSC (modem port) · sl4 IOU mouse (firmware at $C400 on ROM 255/0; $C700 from ROM 3) · sl5 SmartPort · sl6 Disk II |
| Apple //c Plus (1988)     | 65C02 | on  | `apple2cp.rom`, `apple2c-plus.rom`, `apple2c-32Kv0.rom` | sl1 SSC (printer port) · sl2 SSC (modem port) · sl4 IOU mouse (firmware at $C700) · sl5 SmartPort 3.5" (internal drive) · sl6 Disk II (IWM, rear port) |
| Apple //e Enh. PAL (50 Hz) | 65C02 | on  | `apple2e.rom` | — (AUX = ext80) · **PAL timing** |
| Apple //c PAL (Le Chat Mauve) | 65C02 | on  | `apple2c-32Kv0.rom`, `apple2c-16K.rom`, `3420033a.256` | same as //c **+ sl7 built-in Le Chat Mauve RGB** (Adaptateur IIc) · **PAL timing** |

Built-in slots force their listed card onto the SlotBus on profile load (overriding `slot_N_card` settings) and grey out their row in Slot Config. Detail → [DEV § Profile switching](../DEV.md#profile-switching-internals).

**Fresh-install defaults** — no `system_profile` / `slot_N_card` / `hi_res_mode` keys in `state.cfg`:

| | |
|---|---|
| Profile | `Apple //e Enhanced PAL (50 Hz)` — falls back to `Apple ][+` if no //e ROM resolves, then to `Apple //c PAL` when only the //c firmware does (a //c dump and no //e one; a desktop package ships no ROM, and the browser bundle carries both) |
| Display | `Composite (OpenEmulator)` GPU pipeline |
| sl1 | `grappler` — Grappler+ parallel printer |
| sl2 | `mockingboard` — Mockingboard A/C (DIX **scans** $C7→$C1 for it — `boot_unidisk.a` `bdet`; titles that hard-code MB@4 must move it) |
| sl3 | *empty* — the //e's 80 columns are **internal** ($C300 firmware + AUX ext80 under `iieMode`), never a slot card |
| sl4 | `mouseaw` — Mouse, AppleWin HLE — **Apple's mouse slot**, and Extasie calls the $C4xx firmware entries with no scan |
| sl5 | `smartport35` — SmartPort 3.5" |
| sl6 | `diskii` — Disk II |
| sl7 | `chatmauve` — Le Chat Mauve RGB |

The map lives in `kDefaultCards[]` in `SlotConfigurationCoordinator.cpp`; `MainWindow::plugSlotsFromSettings` (now in `MainWindow_SlotConfig.cpp`) applies it. Any `slot_N_card` key in the settings file wins over it.

**//c-class CPU + Chat Mauve rules.** The //c/+/enhanced-//e (NTSC + PAL) and //c PAL profiles have a **65C02 soldered** (`defaultCpu = CMOS`); an `cpu_mode_override = nmos` is *ignored* there (`resolveCpuMode` clamp) — forcing NMOS made their 65C02 ROMs hit KIL opcodes and freeze. The **Unenhanced PAL //e** ships NMOS (like its NTSC sibling) and accepts overrides both ways. The **Le Chat Mauve RGB** card is one of two peripherals allowed on a `noPhysicalSlots` //c (it's the rear DB-15 "Adaptateur IIc", not a slot card; the other is the CPU-socket **Mockingboard 4c** on virtual slot 3, stored under its own key `iic_expansion_card` via `pom2::slotCardSettingKey`, dormant at $C400 until a program writes there, and ONE 6522 behind $C400 and $C480 with both AYs on its port A — `MockingboardCard::setMockingboard4c`, DEV § Mockingboard 4c; a missing `iic_expansion_card` is `mockingboard` on every //c profile, `pom2::adoptIicMockingboardDefault`; an empty one is a removal): user-pluggable on plain //c/+ via a `{empty, Le Chat Mauve}` Slot-Config combo, stored under the adapter's own key `iic_rgb_adapter` (a legacy `slot_7_card=chatmauve` is inherited once, from a //c's own configuration only — a //e's slot 7 is not a //c choice), and a **fixed sl7 built-in on the //c PAL profile**. Profile-forced slots are no longer persisted to `slot_N_card` on exit (quitting on //c used to clobber the user's //e card config).

**Video standard (NTSC/PAL).** Each profile carries a `VideoStandard` (`CpuClock.h`): NTSC (262 lines, 60 Hz, 1.0227 MHz) for US machines, **PAL (312 lines, ~50 Hz, ~1.0156 MHz)** for the three PAL profiles (//e Unenhanced PAL, //e Enhanced PAL, //c PAL). The European //c PAL is the machine that took the **Le Chat Mauve** RGB Péritel adapter on its DB-15 port; French Touch / DIX demos are PAL-timed, so their beam-raced effects and Mockingboard-T2 frame sync only land correctly under PAL. MAME references ([D]) for European PAL: **`apple2eefr`** (//e enhanced France) and **`apple2cfr`** / **`apple2c0fr`** (//c France, UniDisk variant) — all 312 vtotal, 50.146 Hz, 14.2375 MHz pixclock. Not the US `apple2ee` / `apple2c`. **But MAME is not the oracle for the PAL CPU clock**: it carries `// FIXME: some of these values are probably wrong` directly above `A2PAL_1M_CLOCK = 1016966` (`apple2e.cpp:222-224` @ 6676d572; at mame0289 a bare literal, :1485), and POM2's 1 015 625 (the PAL line rate, 15 625 × 65, exact) is within 25 ppm of a logic-analyser trace of a real PAL //e rev B (1 015 650 Hz, a 16-period long cycle every 65 cycles: AccurApple's captures, `CpuClock.h`) and **5× closer** than MAME to a counter reading on another (~1.0153 MHz). Expect ~0.13 % drift when diffing a DIX capture against `apple2eefr`, and do not move POM2's constant on the strength of it — the four candidates and what would settle them are in `CpuClock.h`. Note: MAME's //c FR still has no usable 3.5" media path for an 800K `.po`; DIX on MAME stays on `apple2eefr -sl5 superdrive`. `pom2::switchProfile` (step 10, called by `applyProfile`) calls `controller.setVideoStandard()`, which sets the worker's pacing (`frameIntervalNs`, one frame at the standard's clock: 50.08 / 60.05 Hz) and the 262/312-line geometry in `Memory` (`pushVideoEventLocked`) + `Apple2Display::frameCycleToPos`. The CPU budget `defaultCyclesPerFrame` is one video frame (17030 NTSC / 20280 PAL) paced at frame / clock, so the effective clock IS the standard clock. `setVideoStandard` calls `setCpuClock` on **every slot card plus speaker and cassette** — their emuCycles replay cursors and cycles→samples queues starve under a wrong clock, which is audible — and `setStandardClock` with the UN-accelerated bus clock: the Mockingboard / Phasor AYs and 6522s run from that one (`SlotBusClock.h`), so they follow PAL but never an accelerator (a TransWarp or the //c+ 4× used to make every note 3.5-4× sharp; bug hunt 2026-09-29). SSI263 phoneme lengths are counted against the machine's CPU clock (accelerator included, so a phoneme keeps its length; never the speed menu's pacing) — the speed menu reaches sound only through the host-pacing law above; the IWM stays at its own 7.16 MHz. Pinned by `pal_timing`. CLI: `--preset iie-u-pal|iie-pal|iic-pal` (aliases `frenchtouch`, `chatmauve`).

**ROM identity check**: when the generic `apple2.rom` fallback resolves, or the Enhanced `apple2e.rom` stands in for an Unenhanced //e (no profile-specific dump present), `switchProfile` warns the ROM may not match the selected machine.

Default `cyclesPerFrame` = one video frame: 17030 on the NTSC II/II+/IIe/IIc profiles and **20280 on the three PAL ones** (so 20280 on a fresh install); the **//c+ is 17030 too**: its 4 MHz is the built-in Zip-compatible accelerator (CGGA), a `ZipChip` seated by `EmulationController::installSocketAccelerator` and driven by the //c+ ROM at every reset ($C05A/$C05B; **Esc held at reset → 1 MHz**), with MAME's slot/speaker slow-downs. `$C036` is not modelled. `cpu_mode_override = auto|nmos|65c02` (Machine → CPU menu).

**//c+ MIG + IWM**: //c+ alt firmware (bank 1) drives the Apple MIG gate-array at `$CC00-$CCFF` / `$CE00-$CEFF` + IWM at `$C0E0-$C0EF`. The IWM state machine **is** ported (`IWMDevice`, from MAME `mame0289`, the write-destination latch from `c690a9ed43`, incl. the bit-cell read walker and write windows; deliberate divergences — FCLK timing, no-flux noise, the flux query, the async clear, the slow-8M window — in DEV § IWM) and the Sony GCR drives exist (`Sony35Drive`, `--35-disk1/2/3`), and the //c+ firmware's on-board 3.5" **boot** works through them: the ROM drives the MIG, the MIG selects the drive, the IWM walks the cells, ProDOS boots off the internal bay (pinned `iicplus_boot35`). It needed the IWM's state machine moved off the CPU clock onto the controller's own 7.16 MHz one — a Sony cell is 2.02 CPU cycles, too coarse to place a window edge in (`POM2_IWM_TICKS_PER_CPU_CYCLE`, `CpuClock.h`) — plus a flux query that asked one tick late. The Liron card and the plain //c boot through the OTHER half of that firmware, the SmartPort **bus** — see the next paragraph. The Liron controller ROM **has been publicly dumped** (BMOW/Yellowstone `LIRONALL.bin`, 4 KB, [github.com/steve-chamberlin/fpga-disk-controller](https://github.com/steve-chamberlin/fpga-disk-controller), with full disassembly; MAME still lists it *WANTED* only because it never ingested the dump) and POM2 catalogues it as `roms/liron.rom` (fetched like every dump, never tracked); the UniDisk 3.5's blocks are answered at the **protocol** level (`SmartPortBusDevice`), its own 65C02 running only for CONTROL $05-$07 (`UniDiskProcessor`). → [DEV](../DEV.md#profile-switching-internals).

**//c-class SmartPort (3.5" + HDV)**: on the **32 KB //c** (rev 0/3/4) the machine's own firmware serves slot 5 — its bank-0 `$C500` page and its bank-1 `$C800` code are the Liron's controller firmware relocated (the same protocol, signature and routines at other addresses — so 222 of the page's 256 bytes differ from `liron.rom`'s `$C500` page: the Liron's `$CA8A` retry, `$CCCF` count check and `$CDED` scan are the rev 0's `$CB00`, `$CE3F` and `$CF90`) and it talks to the rear-port drive as an intelligent SmartPort device over the disk port. `IIcExternalSmartPort` answers that bus for the units of the built-in slot-5 card: its own IWM as a register tracker, claiming only bus accesses (PH1 + LSTRB high and PH2 low, the port enabled — on the plain //c with drive 2, the rear connector, selected — or a transaction in flight) and only while a unit holds media; `DiskIICard` keeps the 5.25" and never sees the bus traffic. So a 5.25" boot lists `S5,D1/D2` next to `S6`, `bootFromSlot(5)` / the GUI's Boot on the plain //c enters the real `$C500` and the firmware boots the 3.5" itself, and no `$C500` punch happens while media is mounted. The **//c+** probes the same connector at boot ($F215-$F237, bank 1: drive 1 enabled, fifty SENSE polls) and gets the same answer through its shared IWM, its external chain numbered from 2 behind the internal MIG drive; explicit slot-5 Boot uses the ROM reset scan rather than entering `$C500` directly — an empty internal bay boots the external 3.5", a full one lists both. Pinned `iic_external_smartport` (eight boots: four on the //c, four on the //c+). The host-served **stub** path remains for the **16 KB //c** — ROM 255 has no SmartPort firmware, its `$C500` is not a disk page, and its rear connector takes only a second 5.25" (`DiskIICard` drive 2): `Memory::memRead` punches `$C500-$C5FF` iff the slot is **armed** + holds media; `bootFromSlot` arms, every reset disarms — ROM 255's `$C5` page belongs to its mouse firmware: the `$C7` page calls `$C59B` / `$C5AC` (`$C7B6`-`$C7D2`, the decimal conversion behind the mouse's INPUT), and a stub must not shadow those routines. PR#7 never reaches `$C5` (`$C700` → `JMP $C60B` with drive 2 selected) and boots drive 2 with the stub armed. (The `JSR $C5F8` at `$FAC5` is ROM 0's reset, not ROM 255's.) Pinned `iic_onboard_smartport_smoke`. → [DEV § Storage](../DEV.md#c-class-on-board-smartport-35--hdv-boot).

Profile switching is a full cold reset with strict ordering — `pom2::switchProfile` (`ProfileSwitch.cpp`, called by `MainWindow::applyProfile`) runs steps 0-12 (+6b, 7a), then `publishLocked`; detailed in [DEV](../DEV.md#profile-switching-internals).

CLI `--preset` triggers the same path. Canonical keys: `ii`, `ii+`, `iie-u`, `iie`, `iic`, `iic+`, `iie-u-pal`, `iie-pal`, `iic-pal`; `parsePresetName` (`CliDispatcher.cpp`) carries the full alias table (`apple2`, `apple2plus`, `apple2e`, `apple2c`, `apple2cplus`, `//e`, `//c`, `//c+`, `chatmauve`, …).

## Reset architecture

Three classes of reset (+ one boot shortcut), mirroring MAME's split:

| POM2 verb | Trigger | Behaviour | MAME analogue |
|---|---|---|---|
| `softReset()` | F11, toolbar, AI `POST /reset` body `{"kind":"soft"}` | RAM survives. IIe-class wipes the MMU/IOU/LC except what Sather IIe p. 7-3 keeps (TEXT, MIXED, the key latch — full list in [DEV § Reset architecture](../DEV.md#reset-architecture)); II/II+ leaves LC + display untouched, and the keyboard strobe and key byte survive too ([B] Sather, *Understanding the Apple II*, p. 7-14, Fig. 7.7: the RESET key never reaches the strobe flip-flop; p. 7-6, Fig. 7.2: the soft-switch latch F14's /CLR is tied high, so RESET clears no display switch; p. 5-30: "RESET performs no hardware function at the RAM card" — page images; `Memory::resetSoftSwitchesWarm`). CPU `SP -= 3`, I flag set, PC loaded from the `$FFFC/$FFFD` vector; on a **65C02** D is also cleared ([B] W65C02S data sheet Table 7-1 p. 30; [D] MAME `ow65c02.lst:893` @ mame0289), NMOS leaves it alone. | `reset_w(true→false)` |
| `hardReset()` | F12, toolbar, AI `POST /reset` (`{"kind":"hard"}`, or no body — the default; the query string is ignored), `applyProfile` step 11 | RAM survives; CPU additionally zeros A/X/Y, SP = $FF, P = $24 \| I. **II/II+**: display/LC preserved (same as soft reset). **IIe-class**: MMU wipe (the //c ROMBANK and the RamWorks bank survive); **TEXT and MIXED survive, the DHGR/AN3 latch does NOT** — Sather, *Understanding the Apple IIe* p. 7-3, note 1 to Fig. 7.1: "All soft switches except KEYSTROBE, TEXT, and MIXED are reset when the RESET' line drops low", and MAME `reset_w` clears `m_an3` citing the same figure. POM2 kept DHGR until 2026-11-01, citing both of them for the opposite rule. The ROM's RESET handler is what goes back to text. Pinned `video_scanner_sather`. | `reset_w` + register wipe |
| `coldBoot()` | Toolbar power, AI `POST /reset` body `{"kind":"cold"}`, MainWindow ctor, "Insert + boot" | Wipes user RAM + LC + aux with `00 FF 00 FF…` (MAME's fill — a deterministic stand-in, **not** a measured pattern: real machines differ from each other, DEV § Power-on RAM pattern); full reset; hard reset CPU. | `machine_start` + `machine_reset` |
| `bootFromSlot(N)` | HDV / SmartPort / Disk II Library "Boot" | coldBoot-equivalent (inlined; also arms the //c on-board SmartPort iff N=5, re-bases the cassette via `resetCpuSide()`, clears the debugger transient + resyncs the debug hook, and clears the rewind ring) then `PC = $C000 + N*256` after validating JSR-dispatch trio ($Cn01=$20, $Cn03=$00, $Cn05=$03 — [B] ProDOS 8 Technical Note #20, the boot scan's block-device signature; the 1979 Apple II Reference Manual predates ProDOS). $Cn07 NOT validated (SmartPort cards have $00, the //c block stub $01; the HDV card has $3C like AppleWin's). Mismatch → falls back to `coldBoot`. **Slot 5 on a //c+** is not entered directly: its `$C500` only finds the rear-port device from the ROM's own reset scan, so that case is a `hardReset` (`Memory::iicPlusBootsSlot5ByReset`). | Synthetic shortcut |

Keyboard wiring:

- **Left Alt = Open-Apple** → $C061 bit 7 (//e and //c only: a ][ / ][+ has no Apple keys, so Alt presses nothing there — `PaddleInputs.h`)
- **Right Alt = Solid-Apple** → $C062 bit 7 — both wires have **two** sources (host Alt + the on-screen //e keyboard's latches), held apart and OR'd in `AppleKeyLatch.h`; a source that assigned the wire directly released the other one. Pinned by `apple_key_latch`.
- **The Alt→Apple binding is a setting** — `keyboard_alt_apple_keys` (default **on**; Machine ▸ "Alt keys are the Apple keys"). Off, the Apple keys come only from the on-screen //e keyboard: on a macOS French layout Option is how `{ } [ ] |` are typed, and $C061/$C062 are the PB0/PB1 *fire buttons*, so writing those characters pressed fire. **Windows AltGr never drives them** — it arrives as `CONTROL|ALT` on the right Alt, where it is a text-entry modifier.
- **The keyboard POLICY is GLFW-free** (`KeyChord.h`, same shape and same reason as `MouseGrab.h`; `MainWindow_Input.cpp` static_asserts the mirrored GLFW tokens). It owns three decisions no test could reach while they lived in the callback: the layout letter behind a Ctrl-chord (`glfwGetKeyName`, with the US-positional fallback **only** when GLFW has no name — a key whose cap is punctuation is not the US letter at that position, which is how AZERTY's Ctrl+`,` arrived as `RETURN`), Windows AltGr (`CONTROL|ALT` — it must fire neither `Ctrl+Alt+F`/`Ctrl+Alt+G` nor a Ctrl-letter), and the Alt→Apple setting above. Pinned by `key_chord_policy`, which also **scans the sources** for the GLFW entry points Emscripten implements as `abort()` (`glfwGetKeyName`, `glfwSetWindowMonitor`, …) outside an `__EMSCRIPTEN__` guard — none of them is a compile error, and an `abort()` tears the whole WASM module down.
- **Host Shift → PB2 ($C063) only with the //e Shift-key mod** — setting
  `keyboard_shift_key_mod` (default **off**, as MAME's `kbd_shift_mod`;
  Machine menu, //e profiles). Active LOW: $C063 reads $80 with Shift UP,
  and the game port's button 2 is cut off (`PaddleInputs.h`). A ][ / ][+
  has its own: `keyboard_shift_key_mod_ii` (0 none, 1 SW2, 2 PADDL2 = Shift
  + PADDL3 = Ctrl, 3 SW0 = Shift + SW1 = Ctrl — [D] MAME
  `apple2.cpp:711-713` @ 5bdf5863; mame0289 has two of the three), host Ctrl feeding the Ctrl wire.
- **`game_port_connected`** (default **on**; Machine menu): off, every
  paddle reads 255 and a ][ / ][+'s PB0/PB1 read PRESSED (their pull-downs
  are in the joystick; MAME "polls high if not connected, unlike IIe").
- **`game_port_third_button`** (default **off**; Machine menu, not on a //c):
  the controller has a third button, wired as Apple documents: $C063 reads 0
  at rest, 1 pressed. Off, $C063 floats high. A Shift-key mod on $C063 wins,
  and an active Sirius Joyport reads its own contacts.
- **Ctrl+Alt+F and F10 = full screen ⇄ windowed** (kiosk toggle, see CLI section). **Alt+Enter** does it with the pointer captured (`MouseGrab.h` `isFullscreenChord`). **F8** steps over in the focused Debugger, alongside Ctrl+Space.
- **Ctrl+Alt+G = capture / release the host pointer** for the Mouse Card (a middle click toggles it too; a left click never captures; policy in `MouseGrab.h`) → [DEV § Pointer capture](../DEV.md#pointer-capture-mouse-grab--mousegrabh)
- **Quick save / load** (`QuickSlots.h`, chord policy `KeyChord.h` `quickSlotChord`): Ctrl+Alt+Shift+1…9 save slot N, Ctrl+Alt+1…9 load it, Ctrl+Alt+Shift+0 a new timestamped file, Ctrl+Alt+0 undo the last load. GLFW key POSITIONS (top row, so AZERTY too); never Windows AltGr, never with Super, never while ImGui `WantTextInput`. The top row is accessible on laptops and avoids both the function keys and guest Ctrl+digit chords (Ctrl+2 NUL, Ctrl+6 RS). Slots live beside the session last loaded by name (`part4-slotN.pom2session`), else `<user data>/quicksaves/`. Pinned `key_chord_policy`, `session_machine`.
- F1–F4 / F9–F12 / Ctrl+Alt+F / Alt+Enter / Ctrl+Alt+G / Ctrl+Alt(+Shift)+digit / Ctrl+Shift+P / Left Alt / Right Alt pass the ImGui keyboard-capture gate (`keyboard/KeyRouting.h`, `KeyChord.h` `routeFunctionKey`) — except F3-F8 while the Disk Commander has focus, which are its file keys. The digit chords pass only outside text fields. F5, F7 and F8 act in the focused Debugger, with F5 reserved for browser refresh in WASM. **A held Alt is no Apple key while the user TYPES TEXT** — an ImGui text field (`WantTextInput`) or an editor that declared its keys text (`layout::keysAreText`), never bare `WantCaptureKeyboard`, which a mouse button held on any other ImGui window also sets (`HostAltKeys.h`, 2026-12-05): on a Mac AZERTY layout Option types `[ ] { } |`, and typing them in an editor pressed PB0/PB1 in the guest. A level, not an edge: shown again when typing ends with the Alt held, shown for an F11/F12 reset whatever the typing (Open-Apple + Ctrl-Reset), released on focus loss; pinned `key_chord_policy`.

## CLI

`CliDispatcher` (parser, no `EmulationController` dep) + `CliRunner` (Phase-C runner). Three phases: parse → pre-boot (preset / ROM / display / speed) → post-boot Phase C (deferred actions: `--load [addr:]file`, `--snapshot-load`/`--snapshot-save`, `--session-load`/`--session-save`, tape ops, paste, run, `--break`, step). Actions are submitted in argument order; the first failure skips the remainder. `--step N` queues worker steps without waiting, so a following save is not a post-step checkpoint. **From the first session/snapshot/program load to the `--run`/`--step` after it the CPU worker is parked** (`ProgramLoad.h` `MachineHold`, shared with `POST /program/load`): before 2026-11-29 the restored code ran between `--session-load` and `--load` (measured under `--cpu-max`). The positional-boot gate also waits for `--mount`/`--blank-disk`/`--prodos-folder`, which used to land before or after a `--session-load` depending on the monitor's refresh rate. **A `--mount` written AFTER a `--session-load` is a deferred swap** (`CliAction::Kind::Mount`): the new image into the restored drive, its head/motor/phases kept, run on the UI owner through `SessionLoadQueue::mount` → `MainWindow::mountIntoDrive` (the drive rack's StorageCoordinator path); the replaced detached `(session disk)` is dropped without a write. `--35-disk1/2/3` after a `--session-load` are the same swap for the //c+ Sony drives (slot 0 in `SessionLoadQueue::mount`). **A session records each drive's source file path** (the optional `HOSTPATH` section of its core, `SessionMedia.h` — an older POM2 skips it) unless saved with `--session-save-no-paths` / the File-menu tick / `"omit_paths":true`; **`--session-reopen-disks`** (after a `--session-load`) swaps those files back in, held, a missing one keeping the embedded copy with a warning, an explicit later `--mount` winning; a path saved on the other OS is recognised from its text (`hostPathShape`) and never reaches a file call. Checkpoints, input recordings and tests record no path (`saveSessionFile`'s default). **A session also carries the debugger's working state** (the optional `DEBUGGER` core section, `SessionDebugger.h`: breakpoints with bank/condition/gate, watchpoints, Watch list, cycle mark, symbol/source-map PATHS re-read at restore; written only when non-empty, never in a `.pom2rec`). Restore rule: **replace only when asked (`--session-replace-debugger`, tick, `"debugger":"replace"`) or when the running debugger holds nothing; otherwise keep it and say so** (`--session-keep-debugger` never touches it); `--symbols`/`--source-map` always win. **Run state** (`RUNSTATE` section, 2026-11-30): saved stopped comes back stopped at its PC (the worker parked before the swap), saved running comes back running, an older session keeps the current mode; a held sequence applies it at its end (`MachineHold::settle`). **`--stop`** ends any sequence stopped with the Debugger open, wherever written (`--run` then only sets the PC); `"stopped"` on `/session/load` and `/program/load`. Pinned `session_machine`, `cli_runner`.

Flags: `-p`/`--preset ii|ii+|iie-u|iie|iic|iic+|iie-u-pal|iie-pal|iic-pal`, `--ii-plus` (alias `--ii+`), `--speed`, `--cpu-max`, `--ai-control[=PORT]`, `--display ntsc|chatmauve|mono-white|mono-green|mono-amber`, `--tape`, `--save-tape`/`--save-tape-format aci|wav`, `--35-disk1 path`/`--35-disk2 path`/`--35-disk3 path` (//c+ Sony 3.5": internal, external 1, external 2), `--blank-disk [1|2:]path`
(an UNFORMATTED diskette — no address fields, not an empty image),
`--prodos-folder dir`, `--mount sNdM:path` (a drive by slot+drive, after the boot; replaces a restored disk; remembered at quit like any mounted disk; written after a `--session-load`, an ordered swap into the session's drive), `--load addr:file` (or `--load file`: the address from the name's `#06AAAA` tag, `HostFileTag.h`; or `--load bank:[addr:]file`, bank = main, auxN, lcN or auxNlcN, docs/debugger-banks.md), `--run addr` (PC only, clears a WAI/STP halt), `--break addr`, `--stop` (end stopped, Debugger open), `--symbols file`/`--source-map file` (Debugger, loaded on the UI thread before the first frame), `--paste`, `--step N`, `--trace-brk` (BRK state + PC trace to the log), `--beam-view` (the Beam Inspector's "Beam view" box, from the command line), `--play`/`--rec`/`--rewind`, `--snapshot-save`/`--snapshot-load`, `--session-save`/`--session-save-no-paths`/`--session-load`/`--session-reopen-disks`/`--session-keep-debugger`/`--session-replace-debugger`, `--fujinet[=PORT]`/`--fujinet-serial[=DEV]`/`--fujinet-slot N`, `--rgb-card-invert-bit7[=on|off]`, `--slot N=KEY`, `--ezcolor[=N]` (`--slot N=ezcolor`, slot 4 when bare), `--printer-port N:k=v,…` (docs/printer-detection.md § 12), `--kiosk`, `--watch-disks` (restart when another program rewrites a mounted image, `RebuiltDiskWatch.h`), `--config-profile NAME`, `--tnfs-open-legacy`, `-h`/`--help`, `-v`/`--version`. `printUsage()` in `CliDispatcher.cpp` is the source of truth. **`--save-tape <path>` is honoured on clean shutdown** (`main.cpp`, next to `captureWindowGeometryNow()`), with `--save-tape-format aci|wav` picking the extension when the path has none. The flags that carry a value after `=` — `--ai-control`, `--fujinet`, `--fujinet-serial`, `--rgb-card-invert-bit7`, `--ezcolor` — **reject the space-separated form**: written that way the value used to fall through to the positional-disk branch, so `--ai-control 6503` armed the default port and then complained about a disk image called `6503`.

**Kiosk is a runtime mode, not just a flag**: `MainWindow::toggleKioskMode()`
(Ctrl+Alt+F, F10, View menu, `view.kiosk` palette command, or the in-kiosk menu's
EXIT KIOSK action) moves the GLFW window between exclusive full-screen and
its saved windowed geometry and flips `kiosk_`. The machine is untouched —
kiosk is only windowing + the chrome-free render path + suppressed settings
writes — so no snapshot round-trip is involved. A session LAUNCHED with
`--kiosk` stays settings-read-only for its whole life even after toggling to
the GUI (`settingsReadOnly()`), preserving the documented "a kiosk session
can't disturb your desktop setup" promise.

**Positional disk + kiosk**: `POM2 <disk-image>` mounts the image into the slot its type maps to (`classifyDiskForSlot`: 5.25" Disk II / 400K, 800K or 1.44 MB 3.5" / ProDOS HDV) under the saved profile + slot config, then cold-boots. `--kiosk` adds exclusive full-screen with a chrome-free render path. Kiosk suppresses settings writes; mounted disks still follow the normal media write policy. An HDV goes to a CFFA / HDV / SmartPort card already plugged, or to a card whose bays take a hard disk (Liron, DAN ][, Apple SCSI), else auto-plugs a `ProDOSHardDiskCard` into a free slot (7 preferred, never slot 3 on a //e-class machine); a //c-class profile only takes it on its built-in slot-5 SmartPort (`SlotProvisioningCoordinator`). Pinned: `cli_kiosk`.

The positional (and a dropped file, a drive's file picker, "Insert disk and
boot", File ▸ Open disk from URL) may also be an **http(s) URL, a `.zip`, a
`.7z` or a `.gz`** — `MediaSource.h` turns it into a local image in `<user
data>/media_cache` (curl for URLs, whose redirects POM2 follows itself and never to a local
host (nor the first host, unless the user named it local), the in-process inflater for archives, the first disk image of a zip or a 7z, or
its own .m3u playlist's first with the others unpacked beside it up to 100
disks / 128 MiB — `SevenZipArchive.h`, the LZMA SDK vendored
in `src/third_party/lzma/` behind a `pom2_lzma_` symbol prefix, because
RetroArch links its own copy; the libretro core opens a `.7z` through the
same reader), keyed on the source, so a second mount reuses it
and the guest's writes stay in that copy: the archive and the server are
never written to.

The positional may also be a **TNFS URL** — `tnfs://host[:port]/path/image.po`
— fetched into a local cache (`TnfsMedia.*`) and then booted like any other
image. The scheme is required there: a bare `host/path` is accepted by the
parser but is indistinguishable from a relative filename. Cached by host+port+path,
and a cache hit opens no socket, so a second run works offline.
