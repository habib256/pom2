# Printer emulation, round two — more heads, and the LaserWriter

Follow-on to [`printer_plan.md`](printer_plan.md): the other positions of the
Grappler+'s printer-type DIP switch, and the serial printers.

**Status: all five items shipped.** What is left (rechecked against the code
2026-10-06): the Workstation Card's host-side LocalTalk endpoint
([§ 5.3](#53-what-is-left-in-order)) — the card boots, configures LocalTalk and
answers AppleShare's driver but carries no traffic — and the HP LaserJet, not
started ([§ 6](#6-still-proposed-the-hp-laserjet)).
The living description is [DEV § ImageWriter](dev/printer-imagewriter.md#imagewriter-printer-where-it-sits-and-who-feeds-it)
for the heads and [DEV § Workstation Card](dev/card-workstation.md#apple-ii-workstation-card-workstationcard-and-the-foreign-bus)
for the card; the LaserWriter's two modes (§ 3, § 4) and the derivation of the
card's memory map (§ 5.2) are described here.

## Table of contents

- [1. What the hardware actually supported](#1-what-the-hardware-actually-supported)
- [2. Epson generations and C. Itoh cousins ✅](#2-epson-generations-and-c-itoh-cousins-)
- [3. The LaserWriter, palier 1 — Diablo 630 ✅](#3-the-laserwriter-palier-1--diablo-630-)
- [4. The LaserWriter, palier 2 — PostScript by delegation ✅](#4-the-laserwriter-palier-2--postscript-by-delegation-)
- [5. The Apple II Workstation Card — it boots](#5-the-apple-ii-workstation-card--it-boots) · [5.1 the dump](#51-the-341-0358-a-dump) · [5.2 the memory map](#52-the-memory-map-the-dump-implies) · [5.3 what is left](#53-what-is-left-in-order)
- [6. Still proposed: the HP LaserJet](#6-still-proposed-the-hp-laserjet)

## 1. What the hardware actually supported

**Parallel, through the Grappler+.** `GrapplerCard::PrinterType` models the real
S1 DIP: Epson, NEC 8023 / C. Itoh 8510 / DMP 85, Star Gemini, Anadex, Okidata
82A/83A/92/93, Apple Dot Matrix, Okidata 84 — the families the Grappler firmware
could emit graphics dumps for. A position with no matching head produces the
wrong-DIP garbage a real desk would show.

**Serial, through the Super Serial Card.** A different population, and the one
the LaserWriter belongs to. The SSC's printer tap spools bytes with the same
`drainSpoolFrom` shape a parallel card uses.

| Printer | Lineage | State |
|---|---|---|
| ImageWriter II / I, Apple DMP | C. Itoh | shipped in plan 1 |
| Epson FX-80 | ESC/P | shipped in plan 1 |
| C. Itoh Prowriter 8510A, NEC PC-8023A | C. Itoh | **shipped here** |
| Epson MX-80, MX-80 Graftrax+, RX-80 | ESC/P | **shipped here** |
| Apple LaserWriter (Diablo 630 mode) | Diablo | **shipped here** |
| Apple LaserWriter (PostScript) | delegated | **shipped here** |
| Star Gemini 10X | ESC/P + Star extensions | proposed |
| Okidata 82A/83A/92/93, 84 | Okidata + "Step II" graphics | proposed |
| Anadex DP-9500 | own | not worth it |
| HP LaserJet | PCL | proposed, [§ 6](#6-still-proposed-the-hp-laserjet) |
| Apple Silentype / Scribe | own interface card | out of scope |

## 2. Epson generations and C. Itoh cousins ✅

The Prowriter 8510A and NEC PC-8023A share the DMP font banks.
Their screen dumps use ESC S and four graphics pitches. The parser
distinguishes ASCII and binary proportional spacing commands. See
[the hardware audit](audits/bug-hunt-2026-12-20.md) for the manuals.

ESC/P grew feature by feature across MX → RX → FX; `IwModelProfile` has
`escPFeatures` and the parser gates on it:

| | MX-80 Type II | MX-80 Graftrax+ | RX-80 | FX-80 |
|---|---|---|---|---|
| `ESC K` 60, `ESC L` 120 dpi | ✅ | ✅ | ✅ | ✅ |
| `ESC Y/Z`, Elite `ESC M/P` | — | — | ✅ | ✅ |
| `ESC @`, `ESC 1/3`, `ESC G/H`, `ESC J`, `ESC -`, `ESC W` | — | ✅ | ✅ | ✅ |
| sets `ESC R` | ✅ | — | ✅ | ✅ |
| `ESC *` generic density | — | — | ✅ | ✅ |
| italics `ESC 4/5` | — | ✅ | ✅ | ✅ |
| master select `ESC !` | — | — | — | ✅ |
| scripts `ESC S/T` | — | ✅ | ✅ | ✅ |
| tabs `ESC D` | ✅ | ✅ | — | ✅ |
| vertical tabs `ESC B` | ✅ | — | — | ✅ |
| `ESC e`, `ESC f` | — | — | ✅ | — |
| reverse feed `ESC j` | — | — | — | ✅ |
| proportional | — | — | — | ✅ |

The MX columns are [B]: *MX-80 Type II Operation Manual* pp. 56-57 and *FX-80
User's Manual* (1983) pp. 277-278, Table G-1 (page images). The setting saved
as "Epson MX-80" is the Type II since 2026-12-24: the first MX-80 of 1980 had
no graphics at all, and no manual describes one with `ESC K` alone.

A command the fitted head lacks is treated exactly like an unknown ESC —
dropped with its ESC, following bytes printing as text — except the command's
own parameter and graphics bytes, which are consumed. That is what the
firmware did; a driver aimed at the wrong head *looking* wrong is the diagnosis.

**A gated command with a body is swallowed, not dropped.** Dropping `ESC *`
while its data bytes still stream would print a screenful of them, hence
`BitGraph`'s `swallow` flag. A density of 0 cannot express this: `dotW =
1/horizDens` goes infinite and `fillDots` clamps that to a filled row.

**The screen dump follows the fitted head**: `buildScreenDumpEpson` takes the
graphics command, and the panel picks it from the head's mask (an MX-80 prints
`ESC *` as text).

## 3. The LaserWriter, palier 1 — Diablo 630 ✅

**The historical key.** Beside PostScript, the LaserWriter's back-panel switch
offered a **Diablo 630 emulation**, the daisywheel command set
of the era, so unmodified software could print text. Most Apple II word
processors had a 630 driver, over the serial port.

**It is a third parser over the same mechanism, not a new subsystem**
(`IwLineage`): a Diablo 630 is fixed-pitch text on a page with no graphics, and
`ImageWriter`'s page, plotter, margins, paper, pacing, PDF export and print
history already fit it.

**What is genuinely different is the model of motion.** A daisywheel has no
pitch and no line spacing; it has an HMI and a VMI, indices in 1/120 and 1/48
inch that the driver sets explicitly. Those land straight in the mechanism's
`hmi_`, "the guest saying move exactly this far, which outranks the font".
Proportional mode (`ESC P`) is the exception: there "the HMI affects
only tabbing and word space size (space and backspace)" (90440-00A § 3.9.3,
p. 3-18), so a glyph keeps its own width.

**Backspace overstrike falls out for free.** The 630 had no bold wheel: a driver
printed the character, backed up one HMI and printed it again. The page model
ORs ink, so accents and slashes emerge; a character struck twice in place comes
out no bolder, which is what the LaserWriter does too (its Reference, p. 71).

**Conservative on the grammar.** Everything the parser does not decode falls
through to "unknown ESC, dropped with its ESC", which is what the firmware did;
guessing a parameter COUNT wrong does not lose one command, it desynchronises
the rest of the job. The counts are [B] Diablo's own `90440-00A Model 630/630ECS
API Interface Manual, Rev A (12/82)`, on bitsavers (`pdf/diablo/printer/630/`,
with the Maintenance Manual beside it):

| Sequence | Manual | POM2 |
|---|---|---|
| `ESC US n` | § 3.9.4.1 — HMI = (n − 1) × 1/120", min 0, max 125 | ✅ |
| `ESC RS n` | § 3.9.4.2 — VMI = (n − 1) × 1/48" | ✅ |
| `ESC FF n` | § 3.9.4.3 — lines per page = **n itself**, 1..126 | ✅ decoded |
| `ESC HT n` | § 3.13.1 — Horizontal Position = (n − 1) × HMI, leftmost = 1 | ✅ |
| `ESC VT n` | § 3.13.2 — Vertical Position = (n − 1) × VMI, top line = 1 | ✅ |
| `ESC BS` | § 3.24.7 — back 1/120" | ✅ |
| `ESC L` / `ESC T` | p. 3-13 — lower / top page margin, **no parameter** | ✅ decoded |
| `ESC O` / `ESC &` | § 3.24.4 — bold overprint on / off, also cleared by CR | ✅ |
| `ESC S` | § 3.9.4.1 — returns HMI control to the SPACING switch; p. 3-13 — also clears proportional space | ✅ |
| `ESC X` | § 3.24.11 — cancels the WP modes, **but not** proportional space or settling time | ✅ |
| `ESC CR P` / `ESC SUB I` | § 3.9.4, § 3.23.1 — remote reset / initialize, *"the same conditions that exist at power-up"* | ✅ (POM2's stream is the queue, so both take `resetPrinter()`) |
| `ESC SUB R` / `1` / `3` / `SO` | § 3.23 — error reset, status bytes 1 and 3, memory test | ❌ consumed: POM2 has no error conditions to reset, no memory to test, and this head has no return path for a status byte |
| `ESC W` | § 3.24.5 — shadow print, a second strike 1/120" over; the LaserWriter has it (*LaserWriter Reference*, 1988, p. 67) | ✅ |
| `ESC %` / `ESC N` | § 3.24.6 — carriage settling time to 20 ms | ❌ no settling time in POM2's page model; dropped |
| `ESC =` / `ESC M` | centre, justify: in the LaserWriter's Table 3-5 too | ❌ dropped: they need the whole line before it prints |
| `ESC 3` / `ESC 4`, `ESC G`, `ESC V`, `ESC ,` | § 3.5, § 3.25 — HyPlot, API-2 only | ❌ "HY-Plot" is on the LaserWriter's unsupported list (its Reference, p. 71). Its `ESC .` is "normal printing mode", no parameter |

`ESC S` and `ESC X` each have a mutation control: without them, a driver that
tightens the HMI for one passage prints the whole rest of the job at that HMI.

**The face is a substitute.** A real LaserWriter set Courier from its own font
ROM, which POM2 has no dump of: the shape of the page — pitch, margins, motion —
is right, the letterforms are borrowed.

## 4. The LaserWriter, palier 2 — PostScript by delegation ✅

**Do not write an interpreter.** PostScript is a Turing-complete language with a
full graphics model and encrypted, hinted Type 1 fonts: an interpreter would be
larger than the rest of POM2's printer subsystem, and an almost-right one gives pages that are *subtly* wrong, which is worse than no page.
`ChildProcess` supervises Ghostscript as it does the FujiNet helper.

**Licensing.** Ghostscript is AGPL and POM2 is GPLv3. Running a **separate
process is not linking**, so this is an optional runtime dependency, not a
derived work: POM2 ships nothing of Ghostscript, detects it at runtime, and
degrades to a message naming the Diablo mode as the alternative. Do not turn it
into a library binding without revisiting that.

**PGM, not PNG.** `-sDEVICE=pgmraw` is a five-token ASCII header and raw bytes;
PNG would mean carrying a PNG *decoder*.

**`-dSAFER` is not optional.** The job comes from emulated software, and
PostScript can open and delete host files.

**Off the UI thread.** `PostScriptSpooler` owns a guarded worker and a mailbox.
Rendering inline would freeze the window. It joins its worker outside its own
mutex — the same shape, and the same reason, as `SpOverSlipLink::stop()` — and
`reset()` waits for a render rather than abandoning an unreaped child.

**A serial line has no end-of-file**, so end-of-job is the Ctrl-D drivers send,
with a 1.5 s idle flush for the ones that simply stop. Bytes after the Ctrl-D
start the next job rather than being lost.

**`adoptRenderedPage` is the seam.** The page model is an intensity ramp
(`indexToRgb`), so anti-aliased PostScript text keeps its edges instead of being
thresholded to one bit.

**The test** (`postscript_render`) runs mostly with no interpreter installed; the
branch that needs one renders for real and asserts a drawn box lands where
PostScript put it, because a blank page satisfies "ok" and would hide a wrong
device or geometry.

## 5. The Apple II Workstation Card — it boots

The card's 65C02 runs Apple's own firmware, passes the power-on self-test and
configures the 8530 for LocalTalk. What is left is § 5.3.

**What it is.** The Apple II Workstation Card put a IIe on LocalTalk so it could
reach an AppleShare server and the LaserWriters hanging off the same net —
which is how a LaserWriter was normally connected, the serial port being the
fallback. On board: a **Zilog 8530 SCC** doing LocalTalk's SDLC framing, and a
ROM carrying the card's half of the AppleTalk stack.

**Where the seam is, and why.** LLE at the chip (`Scc8530Device`), the real ROM,
and the card's own firmware driving it. AppleTalk has no published slot-firmware
calling convention — unlike SmartPort (Apple IIc Technical Reference Manual, 2nd
ed.; Apple IIGS Firmware Reference, ch. 7) — so a synthesised interface would be
one no Apple II software knows how to call, and an HLE at the protocol layer is
wrong here (`docs/lle_vs_hle.md`).

**Above the chip**, reaching a LaserWriter is LLAP → DDP → ATP → **PAP** (Printer
Access Protocol); AppleShare also needs NBP and ASP. On real hardware much of
this lives in software the guest loads from disk, not in the card.

**What it would buy:** an *alternative transport* for the PostScript the serial
path already carries (§ 4) — the way most sites wired a LaserWriter.

### 5.1 The 341-0358-A dump

A 64 KiB dump (sha1 `59c8e8c8…`, crc32 `0x63819dcb`) has been identified as
this card's firmware. The identification is from the CONTENTS, not from a
part-number database:

| Evidence | Offset | What it establishes |
|---|---|---|
| `STA $C080,X` / `STA $C08F,X` | several | Slot-card firmware. `$C080,X` with X = slot×16 is *the* Apple II device-select idiom; the sixteen registers behind it are where the 8530 sits. |
| `THOMAS EAGER WROTE THE LAP DRIVERS` | `0x0DB7F` | **LAP = LocalTalk Link Access Protocol.** This ROM carries the link layer. |
| `Apple //e Boot` | `0x0D5A8` | The netboot path — a //e booting from an AppleShare server, which is what this card was for. |
| `%%IncludeProcSet IWEm 1 1` | `0x04A1D` | A LaserWriter print path. `IWEm` is the **ImageWriter Emulator** procset: the card sends PostScript that asks the LaserWriter to render an ImageWriter-shaped page. |
| 8 × 8 KiB banks, all distinct | — | 64 KiB of real content, banked — no mirroring, so the whole dump is live. |
| No Pascal 1.1 signature, no ProDOS block trio, at any 256-byte alignment | — | Correct for a card that is no ProDOS block device, but it proves little: the `$Cn00` page served is not 256-aligned (§ 5.2). |

The "8 × 8 KiB banks, all distinct" row is the one to distrust: bank 3 (file
`0x6000-0x7FFF`) is `$FF` fill apart from six bytes of vector table. § 5.2
replaces that partitioning with the map the code actually implies.

The SCC is [DEV § Z8530 SCC](dev/chip-scc8530.md#zilog-z8530-scc-scc8530device).

### 5.2 The memory map the dump implies

Read out of the dump with a 65C02 disassembler, and stated with the evidence
so it can be re-checked rather than trusted.

**This is an intelligent card: it has its own 65C02.** The image is 65C02
code (`STZ`, `BRA`, `TSB`, `TRB` throughout) with its own vector table, its
own RAM and its own I/O — not a slot ROM the Apple II executes.

| Card-CPU address | What | Evidence |
|---|---|---|
| `$0000-$6FFF` | RAM | The reset routine sizes it by writing `$40 $41 $42 $43` to `$0000/$2000/$4000/$6000` and reading them back — the classic aliasing probe for an 8/16/32 KB fit. |
| `$7000-$7FFF` | I/O, decoded in 256-byte selects | Every absolute reference in the whole dump that falls in this page lands on `$7x00`: `$7000`, `$7500-$7503`, `$7800`, `$7900`, `$7A00`, `$7B00`, `$7C00`. |
| `$7500-$7503` | **Zilog 8530 SCC**, wired A1 = A//B, A0 = D//C | `LDA #$03 / STA $7502 / NOP / NOP / LDA $7502` at `$EE13` is a poll of RR3, which exists in channel A only; `$10` then `$30` to `$7500` are the WR0 Reset External/Status and Error Reset commands. Nothing else in an 8-bit design looks like that. |
| `$7A00` | a **five-bit** latch | The POST writes `$FF` into it with a `DEC $7A00` and then compares against `#$1F` (`$F131-$F139`). It is the card page behind the host's `$Cn00`: 2, and 5 while the RAM test uses pages 0-2 (file `$872C-$8770`). |
| `$7000` | U15 (SRAM A13, ROM A15, two LEDs): status / progress code | Written with `$03`, `$0B`, `$0F`, `$07`, `$04` at each phase boundary, and `$04` immediately before the halt loop. |
| `$7C00` | ROM bank select | Bit 1 selects the half: clear maps file offset `$8000`, set maps offset `$0000`. The far-call trampoline at `$42D1` switches it while executing from RAM. |
| `$8000-$FFFF` | ROM, 32 KB window | Two 32 KB images share it, selected by `$7C00`. The firmware never writes above `$8000` — checked over 2.5 M instructions. |

**The banking is one bit, not three.** File `0x8000-0xFFFF` is a single
coherent image at `$8000-$FFFF`: its `JSR`/`JMP` targets stay inside that
window (142/235 in the top 8 KB alone, and the strays go to the other three
quarters of the same window), its vector table at `0xFFFA` gives
NMI `$ED53` / RESET `$C000` / IRQ `$EE0F`, and all three land on code that
disassembles cleanly — the IRQ handler at `$EE13` is the SCC poll above, and
RESET `$C000` is the RAM-sizing probe. File `0x0000-0x7FFF` is a *second*
32 KB image for the same window, self-consistent the same way, empty above
`$E000`. Both are live: the LocalTalk strings (`THOMAS EAGER WROTE THE LAP
DRIVERS`, `Apple //e Boot`) are in the upper image, the LaserWriter one
(`%%IncludeProcSet IWEm 1 1`) is in the lower. The implementation selects
the half with **bit 1 of `$7C00`**: zero maps the upper file half and two maps
the lower half. `WorkstationCard::ioWrite` (select `$C`) implements this mapping;
the RAM-resident far-call trampoline at `$42D1` supplies the firmware evidence.
`$7000` is a status/progress latch, not the ROM selector.

**The Apple II side of the firmware is in the image, at a fixed offset.**
File `0xC3DA-0xC4BC` is the slot `$Cn00` page — the card copies it into its RAM page `$0200` at boot
(`$C0DA`) and the host's `$Cn00` is a window on that page — and
`0xC800-0xCBFF` is its `$CC00-$CFFF` expansion ROM (the page's `JMP $CC00`);
`$C800-$CBFF` is a window `$C0n0` pages over the card's memory. Listed below at file offsets:

```
C400: A0 04     LDY #$04        ; entry 1
C404: A0 02     LDY #$02        ; entry 2
C408: 48 98 48 A9 00 2A A8 68   ; entry 3, Y from carry
...
C41B: A9 60     LDA #$60        ; the "which slot am I in?" trick:
C41D: 85 FB     STA $FB         ;   put an RTS at $00FB,
C41F: 20 FB 00  JSR $00FB       ;   call it, and read the return
C422: BA        TSX             ;   address off the stack
C423: BD 00 01  LDA $0100,X     ; A = $Cn
C426: 2C 18 C0  BIT $C018       ; RD80STORE
C42A: 8D 00 C0  STA $C000       ; 80STORE off
C42D: 2C 14 C0  BIT $C014       ; RDRAMWRT
C431: 8D 04 C0  STA $C004       ; RAMWRT main
C434: 8D F8 07  STA $07F8       ; claim $C800 for slot n
C443: AE FF CF  LDX $CFFF       ; release everyone else's expansion ROM
C44C: 0A 0A 0A 0A / AA          ; X = slot × 16
C451: A9 71     LDA #$71
C453: 9D 80 C0  STA $C080,X     ; the host↔card mailbox
C466: 4C 00 CC  JMP $CC00       ; into the expansion ROM
```

Every idiom in that block is Apple II host code, and none of it means
anything in the card CPU's own address space (`$C004` is ROM there). So the
card serves these bytes onto the Apple II bus while its own CPU treats them
as data. It works in any slot because the `$Cn` in the code is discovered
at run time, never assumed.

The page as the host sees it (file `0xC3DA` on) does carry the ProDOS / autostart boot
signature in the `LDY #` idiom (`$Cn01 = $20`, `$Cn03 = $00`, `$Cn05 = $03`,
`$Cn07 = $3C`), so the //e scan sees a bootable slot — the network boot. It
has no Pascal 1.1 signature until the card replaces `$Cn00-$Cn13` (ROM `$C4D0`), about 4 s after power-on. Software finds it as an AppleTalk card —
note the `ATLK` string at `0xC518` — not by scanning `$Cn05`/`$Cn07`.

**What the host pokes.** The `$Cn00` page writes `$71` to `$C080,X` and
`$C081,X`; the expansion ROM writes `$50` to `$C080,X` and hits `$C08F,X`.
`$C0n0` pages the `$C800-$CBFF` window (card address >> 10); the calls themselves
go through the shared page (§ 5.3, `WorkstationCard.h` § THE HANDSHAKE). What
each value means, and the [F] left (bit 6 of `$C0n0`, settled by a logic analyser
on U11 during a driver call), is in that header's `$C0n0-$C0nF` entry.

**The firmware runs, and it validates the SCC.** The map above is not a
reading — it was executed. Driving the upper 32 KB with POM2's `M6502` over a
flat test bus, with `Scc8530Device` at `$7500` and the other selects modelled
as latches, the firmware completes its **power-on self-test** and goes on to
program the chip. Two things follow:

* **The clocks are derived, not guessed.** The POST's SCC test is a 255-byte
  loopback ping-pong on *both* channels inside a fixed 8000-poll budget
  (`$F000-$F09E`: `$0105`/`$0106` count down, `$0107`/`$0109` are the send
  cursors, `$0108`/`$010A` the expected-receive cursors). The budget puts a
  **ceiling** on how fast the card CPU may be relative to the SCC: against a
  3.6864 MHz /RTxC, 8000 polls of 31 cycles against 255 characters at
  19200 baud close only below about 2.03 MHz with no wait state — about
  1.99 × Φ0 on NTSC (PAL's 2 × 1.015625 MHz passes by a hair) — because a
  faster CPU burns the polls before the 255th byte arrives. The board clocks
  that CPU from the bus Q3, ~2.045 MHz ([A] markadev AppleII-RevEng
  @ c36f316b, the 820-0204-B trace read from its KiCad source: edge pin 37
  → U2 7405 → U10 pin 37; [B] IIe Technical Reference Table 7-5, OCR), with
  RDY from the ASIC's LRDY; and [C] the firmware's LocalTalk transmit loop
  (61 cycles a byte against a one-byte transmit buffer) needs at least
  ~1.76 MHz, so Φ0 is ruled out. Q3 is just past the POST's ceiling, so
  something on the card stretches its cycles: POM2 charges one wait cycle
  per SCC access since 2026-12-17 (`kSccAccessWaitCycles`, [F], bracketed
  1..4 by the POST and the transmit loop) and runs the card at 2 × Φ0.
  Independently, the firmware's
  final configuration is WR12/WR13 = 6 with WR4 selecting the x1 clock, and
  `3686400 / (6 + 2) / 2` is exactly **230400** — the LocalTalk bit rate. So
  **/RTxC is a 3.6864 MHz crystal**, and that one is pinned from both sides.
  PCLK is not: [A] the same trace wires U10's Φ2 (pin 39) to the SCC's PCLK
  (pin 20), ~2.04 MHz. POM2 passes 3.6864 MHz as PCLK, a stand-in that
  changes nothing here — every WR14 the firmware writes (`$71`, `$41`) takes
  the baud-rate generator from /RTxC.
* **Where it ends up.** WR4 = `$20` (SDLC, x1 clock), WR3 = `$DD` (receiver
  enabled, 8 bits, address search, hunt), WR11 = `$F2` (receive clock from the
  DPLL, transmit from the BRG), WR14 = `$41` (BRG enabled from /RTxC), 230400
  bit/s. That is a LocalTalk node, configured by Apple's own driver, against
  POM2's chip.

This is pinned as `scc8530_workstation_firmware`
(`tests/scc8530_workstation_firmware_test.cpp`), ROM-gated so it skips
cleanly. Read the header comment there before changing it: the harness is
deliberately **not** a card emulation — it borrows `Memory` in flat test mode
and shims the I/O page by decoding effective addresses around each step.

### 5.3 What is left, in order

❌ **A host-side LocalTalk endpoint.** Not started (2026-10-06): the seam exists
and works (`Scc8530Device::setFrameCallback` / `receiveFrame`), but nothing
outside the chip and its tests installs a callback. The card disables its
receiver while transmitting, so an endpoint must wait for WR3 D0 before
answering. Frozen by the scope ruling: [CARDS-002](backlog/cards.md).

Done, with where each is described:

- The 8530 SCC, pinned against the datasheet and against this card's own
  firmware (`scc8530_smoke`, `scc8530_workstation_firmware`). SDLC framing comes
  from the Zilog manual, since MAME does not model it; every site is marked
  `SDLC (datasheet, not MAME)`.
- A bus for `M6502` that is not `Memory`: `Memory::ForeignBus`,
  `docs/PERFORMANCE.md` § 9 (the numbers) and § 8 (why not the obvious designs).
- The card: `WorkstationCard`, catalog `workstation`, `workstation_card_smoke`.
  It acquires a LocalTalk node address and transmits: `0B 0B 81` is lapENQ, and
  once it holds `$0B` it broadcasts short DDP datagrams.
- The host handshake: not at `$C0nX` — the card patches the host's own code in
  the `$Cn00` page (the `JMP` operands at `$CnBB`/`$CnBC`, the block-move
  operands, `SEC` over `CLC` to release a spin), with data through `$CnEA` and
  `$02A9` as the handshake. `WorkstationCard.h` § THE HANDSHAKE has the map;
  `$C0nX` other than `$C0n0` and `$C0nF` bit 4 stay unmodelled. AppleShare IIe
  Workstation's ATINIT passes the card's diagnostics and reaches its menu. The
  card firmware counts anything that is neither SCC nor timer as a spurious
  interrupt (`$EE07`); it does interrupt the host when an asynchronous call
  completes (`$C51D`, `$7B00` bit 2). `WorkstationCard::hostStrobeLog()` records
  what a guest does.

## 6. Still proposed: the HP LaserJet

Not started; recorded so the analysis is not lost.

The LaserJet was parallel, so it *did* hang off a Grappler+ — but the Grappler
had no DIP position for it, so its graphics dumps produced text garbage on one,
which POM2 would reproduce for free. In text it worked with no driver at all;
serious software (AppleWorks 3.0, Publish It!) drove it with real PCL.

PCL is a fourth lineage and, unlike the Diablo, genuinely does not fit the
matrix mechanism: a LaserJet composes a whole page at 300 dpi and ejects it on
`ESC E` or a form feed. Phases would be PCL text (`ESC E`, orientation,
margins, pitch) then PCL raster (`ESC *t#R`, `ESC *r#A`, `ESC *b#W` with
compressions 0/1/2), which is what the AppleWorks driver actually emitted.
Downloadable soft fonts are not worth implementing — consume `ESC )s#W` and
`ESC (s#W` cleanly instead.
