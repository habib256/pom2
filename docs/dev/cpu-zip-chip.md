# Zip Chip

How the 4 MHz accelerator in the CPU socket decodes its registers, sets its speed and slows down, and on which machines.

Files: `src/ZipChip.h`, `src/ZipChip.cpp`, `src/CpuSocketAccelerator.h`, `src/Memory.cpp`, `src/M6502.cpp`, `src/EmulationController.cpp`

Zip Technologies' chip replaces the 6502 in its socket, so it is not a slot card. Ported from MAME
`src/mame/apple/apple2e.cpp`, the "4 MHz Zip Chip" CPU type of `apple2_sysconfig_accel` (:3739-3749 @ mame0289),
the same code that runs the //c Plus's licensed built-in Zip. Line numbers below are that file's.

**UI.** Devices ▸ Accelerators ▸ "Zip Chip (4 MHz, CPU socket)", key `zip_chip` (default off), owned by
`EmulationController::setZipChipInstalled`. The //c Plus seats its own instance at every profile load
(`installSocketAccelerator`): its 4 MHz is this chip, driven by its ROM at reset, not a fixed profile budget.

## Seam

- `CpuSocketAccelerator.h` is abstract and header-only, so the dozens of targets linking `Memory.cpp` gain no
  link dependency.
- Memory calls it on the `$C000-$C0FF` slow path only, just before the soft-switch dispatch: reads in
  `memReadSlowBody`, writes in `memWrite`. The RAM fast path is untouched (PERFORMANCE §§ 8.2/8.5).
- It is called (`Memory::activeAccel`) in `iieMode` with no //c profile; on the //c Plus; on a plain //c for a
  part that `fitsAppleIIc` (the Zip Chip, `accelOnIIc_`); on a ][ / ][+ for a part that `fitsAppleII` (the Zip
  Chip; a bool cached when the part is seated, `accelOnII_`, so no virtual call per access).
- **Plain //c overlap**: the registers sit where the //c's IOU decodes `$C058-$C05F` (mouse and VBL switches with
  IOUDIS off, DHIRES with it on). The manual's rule is the address's (p. 24: locked, every access is the
  motherboard's; the four unlocking writes to `$C05A` reach it, so they are DisVBL on a //c with IOUDIS off), and
  the //c Plus runs the same model on the same IOU (`ZipChip.h` § Machines; pinned `zip_chip_iic_boot`).
- `Memory::cpuSpeedMultiplier()` = the SlotBus (TransWarp) multiplier while a slot card runs fast, otherwise the
  chip's: never their product (~14× with both fitted). The controller's three chunk sites sample it there, so
  the emuCycles fan-out (`applyAcceleratorClock`) works unchanged and the AYs/6522s stay on the stock bus clock.
  When the speed is read: docs/dev/card-transwarp.md § TransWarp (Applied Engineering).

## Registers

`c000_w` :2512-2598, `c000_r` :2187-2231 @ mame0289.

| Address | Write | Read, unlocked |
|---|---|---|
| `$C058` / `$C059` | — | `$C0` / `$20` |
| `$C05A` | ×4 `$5A` unlocks, `$A5` locks, anything else (unlocked) stops | `$00` |
| `$C05B` | goes | status; bit 5 = "LC caching disabled" (`$C05F` bit 7) |
| `$C05C` | slot/speaker slow-down mask | mask |
| `$C05D` | speed (§ Speed) | `$00` |
| `$C05E` | bit 7 disables the delays | STATEREG-like |
| `$C05F` | game I/O flags | `$00` |

- `$C05B` bit 5: [B] Zip's electronic manual, [A by report] MAME PR #15464 on a //c+ and a Zip 8000; the paper
  manual p. 22, which makes it the paddle delay, is wrong.
- **Any write between the four `$5A`, RAM and stack included, cancels the unlock**: `flatBus_` diverts every write
  to `memWriteSlow` while a count is under way, nothing on the hot path (`Memory::noteUnlockWrite`).
- **Writes reach the motherboard** (MAME `do_io` on each), so AN0-AN3 work locked or not, except by the manual's
  p. 24 rule: an unlocked access to `$C05A-$C05F`, read or written, made by code in the cache stays in the chip.
- `ZipChip::staysInChip` takes an instruction for cached once it has run unlocked, with the chip on and outside a
  slow window; it remembers 32 of them by address, not a cache ([F], `ZipChip.h`: the manual's own outline, which
  reads its code once and runs it once, is still judged uncached). Left out: the host's own accesses; the
  //c Plus's soldered chip, whose writes do reach the board ([B] IIc Technical Reference App. H p. 626); the four
  unlocking writes; a socket CPU halted by a TransWarp or a DMA card.
- An unlocked + fast *read* of `$C058`/`$C059`, and any on the //c Plus, skips the annunciator (MAME's "executes
  from cache").

## Speed

- The `$C05D` speed (4 MHz at reset), or stock when disabled. `$C05D` (written unlocked) uses the bits the
  manual's Table 2 p. 19 names (Clk2/3 … Clk5/6, Clk/2, Clk/4, Clk = 4 MHz), which reproduce Table 3's 19 printed
  rows (pp. 22-23, page image), 0.6667 to 4.0000 MHz; `$80-$83`, which the paper Table 3 omits, run at 1.0000 MHz
  ([B] the electronic manual prints the row). MAME has no case for `$C05D`.
- **Slow-downs**, at the stock clock whatever the set speed (manual p. 21):

| Trigger | Length | MAME @ mame0289 |
|---|---|---|
| a masked slot's `$C0nX` | 52 ms | :1531-1535 |
| a speaker toggle (mask bit 0) | 5 ms | :1880 |
| a PTRIG read (game-I/O bit 6) | 5 ms | :2010 |

- The later end wins: a click inside a slot window does not shorten it ([B] IIc Technical Reference 2nd ed. p. 330
  and Zip's electronic manual; MAME re-arms). Delays are emuCycles deadlines against the stock clock
  (`setStockClockHz`, set from `setVideoStandard`).
- Reset (:1493-1511 @ mame0289): locked, mask `$E4`, game-I/O `$40`, default speed ([A by report], `ZipChip.h`; not
  measured on a 4 MHz chip).
- Boot speed defaults to fast (`zip_chip_boot_fast`); MAME's config defaults to Standard and calls itself an
  approximation of the chip's own Esc/space boot logic.
- The IWM (//c Plus, Liron) converts every CPU span to crystal time in both directions, so below stock its clock
  runs AHEAD of the CPU's count (`IWMDevice::tick`, `gainedCycles_`).

## Machines and CPU

- Decoded on the ][, the ][+, //e-class machines with slots, the //c Plus and a plain //c (1987 manual pp. 9-11,
  ZIP CHIP II manual p. 11). [B] 1987 manual p. 1 and p. 5 ("Installing the ZIP CHIP in an Apple // Plus"), the ZIP
  CHIP II manual's cover and p. 5; [D] MAME's `apple2.cpp` has no accelerator.
- **The chip is the CPU** ([B] Table 1 p. 18, "65C02 Processor Chip"): while it is decoded, a ][, ][+ or
  unenhanced //e dispatches 65C02 (the NCR subset; the flavour is [F]) through `M6502::setSocketCmos`, kept in
  step by `Memory::syncSocketCpu` from seating, `setCpu`, `setIIEMode` and the ROM load. Disabled by `$C05A` or
  Esc, it is still the CPU. `getCpuMode()` (settings, snapshots, the SDK's state check) stays the machine's own.
- Every ][ / ][+ reset reaches `onReset` ([B] ZIP CHIP II manual p. 16).
- The FASTChip //e stays a //e part ([B] its User's Guide p. 26): seated and inert on a ][ / ][+, greyed in the
  menu, refused by `Core::setAccelerator`.

**Open** on a ][ / ][+ (`ZipChip.h` § Machines): `$C05E` bits 4-7 read 0 [F]; the reset firmware's keys on a machine
without Open-Apple [F]; a 48K machine without a language card [F]; and no cache, so a Saturn, Titan or Legend card
or a DMA card works without the configuring the manual asks for (v3 p. 2, 1987 p. 15). `$C05B` bits 0-1 read 64K
where Table 1 lists an 8K cache [F].

## Snapshot

A Memory trailer section (the chip has no slot). The blob is version 1 (the 1.3.3 layout) while `$C05D` is `$00`,
version 2 once a speed is set, version 3 once a cached `$C05A-$C05F` access is known.

## Tests

| Test | Checks |
|---|---|
| `zip_chip` | lock/unlock incl. a cancelled sequence; AN0 through locked and unlocked accesses; the register reads; `$C05A`/`$C05B` visible in the cycles a frame burns and in `emulatedCpuClockHz`; the slot-6 window; a paddle window inside it and across its end; the delay disable; reset; the ][+ (registers, the 4 MHz frame, `$C05E` with bits 4-7 at 0, the language card, the slot-6 window, both resets); the socket's 65C02 beside the TransWarp's on a ][+ and an unenhanced //e; the `$C05D` table byte by byte; the cached writes; snapshot blob versions 1 to 3 |
| `zip_chip_apple2_boot` | a ][+ boots a copied DOS 3.3 with Apple's PROMs and with POM2's own |
| `zip_chip_iic_boot` | the plain //c ROM boots DOS 3.3 with the chip at 4 MHz, then a guest unlocks it, reads its `$C05C` mask and sets 2 MHz |
| `pom2_core_harness` | ][+ ratio ≈ 4, FASTChip refused; a plain //c takes the Zip Chip and refuses the FASTChip |
| `session_machine` | a ][+ session rebuilds accelerated, on a 65C02 |

## ZipChip: evidence for the $C05D speed register and the reset defaults
Source: src/ZipChip.h (§ Speed register $C05D)

[B] p. 23 NOTE: "These speeds are for cache reads and writes only. Apple
    accesses will still be at normal Apple speed." No cache is modelled:
    every cycle runs at the set speed, which
    is the manual's own figure for "a program [that] can run totally
    within cache memory". p. 17 (page image): on a cache miss the chip
    "slows down to normal Apple speed (1 megahertz)". So a program that
    misses the cache runs SLOWER on the real chip than here when the set
    speed is above the Apple's, and FASTER when it is below (0.6667 MHz
    cached, 1.02 MHz for every Apple access).
[B] The range, p. 17 (page image): cached data is accessed "at system
    speed (.666 to 4.0 megahertz)" — Table 3's lowest and highest rows.
[B] Reset: the manual, p. 15, says "A configure once set will remain in
    effect until the next power off or CTRL - OPEN APPLE - RESET." POM2
    clears $C05D to $00 (4.0000 MHz) on every RESET, with the other
    registers, as MAME's accel_reset does for those (:1493-1511). p. 16
    (page image), of CTRL - OPEN APPLE - RESET with the space bar held:
    "The ZIP CHIP options set with Configure will remain in effect" — so
    that reset at least keeps them, against p. 15's sentence. A plain
    RESET that keeps the configuration on a real chip would make POM2 wrong
    for all the registers, not this one only (open item; no change here).
    [B] The v3 manual p. 16 (page image) reads the other way: "Pressing the
    <SPACE> bar during any reset directs the ZIP CHIP not to reset its
    configuration to the default configuration" — without Space, a reset
    restores the defaults, as POM2 does. That manual covers the 4 MHz ZIP
    CHIP II-4 (Model 4000) as well as the II-8 (its guarantee page, page image
    of asimov 8MHZ_ZIPCHIP.pdf), and its p. 15 repeats the 1987 sentence, so
    both readings stand in one manual. The 1987 chip may differ.
    [A by report] MAME PR #15464 (hardware, ZipChip.h § Sources): reset is "always
    restoring default register state on a //e or //c configured with Zip
    Chip". [F] The 4 MHz Zip 4000 itself was not measured.
[C] The //c Plus ROM writes $C05D once, `STZ $C05D` at $FE71 (bank 1, its
    reset path $FE54-$FE76): $00 = 4.0000 MHz, so the //c Plus still runs
    at 4 MHz after reset. [A by report] Its CGGA has the other speeds: M.
    Caret's commented listing of that ROM (gist.github.com/mgcaret/
    022bd0bb3ee71f28429972523556416e, 2017) says "the ZIP chip 2.0 software
    has no problems detecting and configuring the IIc Plus accelerator" and
    lists the "clock scaler" as "present in the hardware but unused". [F]
    The speed of each value there, not published. POM2 uses the same decode there.

## ZipChip: machines it fits, open points, hazards not reproduced
Source: src/ZipChip.h (§ Machines)

The plain //c: [B] 1987 manual pp. 9-11 (text layer, the
installation in a //c: "the 6502 or 65C02 CPU chip ... between rows 18
and 19 on column E"; p. 11, "Pressing the keys CTRL- OPEN APPLE- RESET on
Apple //e and //c will also startup"); v2/v3, "A NOTE FOR APPLE //c
OWNERS: Apple //c users are never required to use the configuration
software" (text layer). Its registers sit where the //c's IOU decodes
$C058-$C05F (DisXY/EnbXY, DisVBL/EnVBL, the X0/Y0 edges with IOUDIS off;
reserved, and DHIRES at $C05E/F, with it on — Memory.cpp softSwitchAccess,
[D] MAME apple2e.cpp:1811-1850 @ mame0289 quoting the IIc Technical
Reference). The manual's rule is the address's, not the machine's
(p. 24): locked, every access is the motherboard's; the four unlocking
$5A writes to $C05A "do affect" it — on a //c with IOUDIS off that is
DisVBL, so a program that unlocks the chip there turns the VBL interrupt
off as the real one would, and an `STA $C05B` that enables the chip is
EnVBL as well on its first pass (`staysInChip`, ZipChip.h § Register interface).
The //c Plus runs the same model on the same IOU (its CGGA), so nothing
//c-specific is added. [F] No report of a Zip measured in a //c was
found; settled by the unlock sequence run on a real //c with a Zip,
mouse firmware active, VBL interrupt watched.
[B] ZIP CHIP Instruction Manual (1987), p. 1 (page image): "a speed-up card
    on a chip for the Apple // Plus, Apple //e and the Apple //c computers";
    p. 5, "Installing the ZIP CHIP in an Apple // Plus": the CPU "is located
    on the motherboard on row H, columns 6 through 9".
[B] The later manual for the ZIP CHIP II (asimov `documentation/hardware/
    accelerators/Zip Chip Instruction Manual v3.pdf`, page images): cover,
    "The fastest accelerator for the Apple II, II+, IIe and IIc Computers";
    p. 5, "Installing the ZIP CHIP in an Apple II(+) Plus".
[D] MAME's ][ / ][+ driver (apple2.cpp @ mame0289) has no accelerator at
    all: the Zip is modelled only in apple2e.cpp. No grade A: no report of
    a Zip Chip measured on a real ][+ was found.
Open on a ][ / ][+, each with what would settle it:
[F] $C05E bits 4-7 read 0 (no //e paging switches; Memory::zipStateByte).
    Whether the chip's own decoder latches $C000-$C00B writes there: STA
    $C001/$C003/$C005/$C009, then an unlocked $C05E read, on a real ][+.
[F] The chip's start-up firmware reads keys (Esc, Space, Open-Apple) that a
    ][+ partly lacks: it has no Open-Apple key, and the 1987 manual p. 11
    names CTRL - OPEN APPLE - RESET "on Apple //e and //c" only. A hint
    only, for another product: the Rocket Chip's manual (1988, p. 10, text
    layer) says "Any Apple II or II Plus without a paddle/joystick attached
    will cold boot every time that CTL-RESET is hit", its firmware taking
    the paddle button for Open-Apple. POM2 models no reset firmware (Esc at
    power-up = `setBootFast(false)`). Settled by Ctrl-Reset on a real ][+
    with a Zip, with and without a joystick.
[F] Whether a 48K ][ / ][+ without a language card takes the chip. POM2's
    ][ and ][+ always have one (MemoryLanguageCard.cpp), so $C05E bits 0-1
    always mean something. Settled by a real 48K ][+.
[B] Documented hazard POM2 does not reproduce: no cache is modelled, so a
    ][+ with a Saturn, Titan or Legend RAM card, or a DMA card (the Z80
    SoftCard), runs under POM2's Zip as if configured. The real chip needs
    configuring: v3 p. 2 (text layer), "Apple II + with a Titan 128K RAM
    card / Apple II + with a Legend 32K RAM card"; 1987 p. 15 (text
    layer), NOT CACHED "is used only when you have bank switched memory
    cards in slots other than the Apple auxiliary slot"; 1987 p. 1 (page
    image), "except some of those that use Direct Memory Access [DMA]".
[F] $C05B bits 0-1 read 11 (64K), as MAME has it (:2207-2208). [B] 1987 Table 1
    p. 18 lists "8k TAG Cache" and "8k DATA Cache", and Table 2 p. 18 codes
    8K as 00 (page image). Not changed: which size a given chip reports is
    not known. Settled by an unlocked $C05B read on a real Zip Chip.
