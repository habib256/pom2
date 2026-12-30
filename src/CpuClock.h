// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// 6502 clock: 1.0227 MHz. The Apple II master oscillator runs at
// 14.31818 MHz; the CPU clock is that divided by 14, with a "long cycle"
// every 65 cycles to keep television scan-line timing aligned with NTSC
// (colour subcarrier). We use the nominal value — long-cycle timing
// isn't modelled.

#ifndef POM2_CPU_CLOCK_H
#define POM2_CPU_CLOCK_H

#include <cstdint>

inline constexpr int POM2_CPU_CLOCK_HZ = 1022727;

// Hard ceiling for the per-frame worker cycle budget (turbo). ONE constant
// shared by the CLI `--speed` clamp and the AI server's POST /speed so the
// two knobs cannot drift apart (the invariant used to be enforced by prose
// pointing from one literal at the other). ~2 M ≈ 117× realtime covers every
// legitimate turbo use; an unbounded budget freezes the UI for seconds per
// frame while the worker holds the state lock, and stop()'s park guarantee
// relies on frames staying bounded.
inline constexpr int POM2_MAX_CYCLES_PER_FRAME = 2'000'000;

// ── The IWM's own clock ─────────────────────────────────────────────────
//
// The Integrated Wozniak Machine does not run on the CPU clock. On a //c /
// //c+ it is wired to 7M, 14.31818 MHz / 2 = 7.159 MHz ([B] Apple IIc Technical Reference, 2nd ed.,
// p. 326, pin 24): seven ticks per CPU cycle, eight in the long cycle that ends each video line (p.
// 375), so 456 a line. POM2 counts seven everywhere, 0.22 % low, on the drive's side as well.
// MAME's window constants (28 / 14 / 36 / 18 ticks) are in the same unit.
//
// It matters because of the 3.5" Sony drive, and only there. A 5.25" bit
// cell is 4 µs ≈ 4 CPU cycles, so a state machine clocked in whole CPU
// cycles has four samples per cell and enough room to place a window edge.
// A Sony cell is 2 µs = **2.02 CPU cycles**: two samples, and a resync that
// can only land on a cycle boundary is half a cell out. Measured
// consequence, before this constant existed: ~4 address fields recovered per
// revolution and zero complete sectors, while the same track decoded 12/12
// with no IWM in the path (`tests/sony35_iwm_read_path_test.cpp`).
//
// So `IWMDevice`'s state-machine clock and `Sony35Drive`'s flux timeline are
// both denominated in these ticks. Everything crossing back out to the rest
// of POM2 — `tick()`, snapshots, the sound sinks — stays in CPU cycles.
inline constexpr int POM2_IWM_TICKS_PER_CPU_CYCLE = 7;

// ── Video standard (machine timing) ─────────────────────────────────────
//
// NTSC and PAL Apple IIs differ in the *whole machine clock*, not just the
// colour encoding. The European/French machines (and the Apple //c that took
// the Le Chat Mauve RGB adapter on its DB-15 port) run PAL: a 14.25045 MHz
// master oscillator, 65 cycles/line × 312 lines/frame. French Touch / DIX
// productions are timed to this 50 Hz / 312-line geometry, so beam-raced
// effects and the Mockingboard-T2 frame sync only land correctly under PAL.
//
//   NTSC: 14.31818 MHz / 14 = 1 022 727 Hz, 262 lines, 60 Hz
//   PAL : 1 015 625 Hz (= 15 625 Hz line rate × 65), 312 lines, 50 Hz
//
// [B] The PAL frame, from Apple's own French manual ("Apple //e Manuel de
// référence", Apple 1982, page images; retronik.silicium.org, Info/Apple_II):
// p. 158 "Le comptage des lignes verticales est de 312 au lieu du standard
// 312.5"; p. 154 (text layer) the display addresses repeat "50 fois par
// seconde"; p. 145 the master oscillator is 14.25045 MHz. (p. 157 still says
// the counter resets at 262: left from the American text.)
//
// PAL clock provenance — DO NOT "fix" this toward MAME, it is already the
// more accurate number (corrected 2026-07-30; the previous note here had
// the reasoning backwards):
//
// An Apple II scanline is 65 CPU cycles but 912 MASTER-clock periods, not
// 910: 64 cycles of 14 periods plus one stretched "long cycle" of 16. That
// long cycle is why the NTSC machine's line rate is the famously off-spec
// 15 699.8 Hz (→ 59.92 Hz frame), and why its true long-cycle-AVERAGED CPU
// clock is 14 318 180 / 912 × 65 = 1 020 484 Hz.
//
// CONFIRMED IN PRINT 2026-11-01, where this used to be POM2's own derivation.
// [B] Jim Sather, `Understanding the Apple II` (1983), p. 3-3, Table 3.1 p. 3-4, p. 3-12, p. 8-28 (page images):
// "The normal 6502 machine cycle lasts 14 PERIODS or about .978
// microseconds. The long cycle lasts 16 PERIODS or about 1.12 microseconds.
// There are three frequencies involved here: the primary frequency at which
// the 6502 is operated for 64 out of 65 cycles, 1.0227 MHz; the secondary
// frequency at which the 6502 operates for 1 out of 65 cycles, .8949 MHz;
// and the composite frequency which actually is the number of machine cycles
// per second, 1.0205 MHz." Ch. 8 says 912 again from the other side: "560 out
// of 912 14M periods are displayed in a horizontal cycle (remember the long
// cycle)". And ch. 3 gives the long cycle its REASON, which is also why POM2
// does not need to model the stretch: there are 3.5 COLOR REFERENCE cycles in
// a scanner cycle, so the burst phase alternates 180° every cycle and would
// alternate every LINE too, 65 being odd — "by delaying video shift timing
// half a color reference period once every horizontal line, the same
// beginning phase relationship occurs every horizontal line." POM2's renderer
// restarts each line at the same phase, which is that effect; and a 6502
// counting cycles sees 65 either way, because the long cycle is one cycle,
// merely a longer one.
//
// ── A DEFINITIONAL INCONSISTENCY POM2 KEEPS, now that both numbers are
// ── sourced: NTSC below is the 64-of-65 frequency (1 022 727 = 14.31818/14,
// Sather's "primary"), while PAL is the long-cycle AVERAGE (1 015 625). The
// two lines are therefore not the same KIND of number. Sather's composite —
// the one that "actually is the number of machine cycles per second" — is
// 1 020 484 Hz for NTSC, so POM2's NTSC cycles→seconds conversions (audio
// queues, SSI263 phoneme lengths, the cassette) run 0.22 % fast against real
// hardware where the PAL ones do not. NOT changed: 0.22 % is inaudible, the
// constant is documented in CLAUDE.md and pinned by a dozen tests, and the
// emulated BEAM is unaffected — `advanceCyclesVideo` and `floatingBus` derive
// the scanline from 65 × 262 = 17 030 cycles, not from this. What would be
// gained by changing it is a correct wall-clock frame rate (59.92 Hz rather
// than 60.05) and conversions that match the silicon on both standards.
//
// The PAL crystal 14.250450 MHz was chosen so that the SAME 912-period line
// lands exactly on the PAL broadcast line rate: 912 × 15 625 = 14 250 000.
// So for PAL the long-cycle average is simply 15 625 × 65 = 1 015 625 Hz —
// the value below, accurate to 0.003 % of 14 250 450 / 912 × 65.
//
// Cross-check of the alternatives:
//   * 14.25045/14 = 1 017 889 Hz is the NAIVE divider — it ignores the long
//     cycle and is 0.22 % fast.
//   * [D] MAME's `m_pal ? 1016966 : 1021800` (apple2e.cpp:1485 @ mame0289) is
//     NOT long-cycle-averaged either:
//     1016966/1021800 == 14250450/14318180, i.e. MAME scales its NTSC figure
//     by the crystal ratio, and that NTSC figure is itself 0.13 % above the
//     true 1 020 484. MAME's PAL number inherits the same 0.13 % error.
//
// MAME oracle for European //e PAL work is `apple2eefr` (enhanced France),
// NOT the US `apple2ee`. Its `-listxml` screen reports the true PAL geometry:
//   vtotal=312, refresh=50.146252 Hz, pixclock=14 237 524 Hz (≈14.2375 MHz),
//   CPU W65C02 @ 1 016 966 Hz (= pixclock/14). Use that machine for
//   like-for-like DIX / French Touch captures; `apple2ee` is NTSC-only.
//
// ── WHICH PAL CLOCK IS RIGHT? Four candidates, no settled answer ────────
// This matters because DIX / French Touch is PAL-timed and beam-raced, so a
// 0.1 % clock error walks a raster effect across the frame. Checked against
// primary sources 2026-11-01 (do not "correct" POM2 toward MAME here):
//
//   1 015 625 Hz  POM2. The PAL LINE RATE derived exactly: 15 625 Hz
//                 (625 lines x 25 Hz) x 65 cycles per line. No rounding.
//   1 016 966 Hz  [D] MAME `A2PAL_1M_CLOCK`, apple2e.cpp:222-224 @
//                 6676d572 (2026-09-02, after mame0289), under
//                 `// FIXME: some of these values are probably wrong`; at
//                 mame0289 the same value is a bare literal (apple2e.cpp:1485)
//                 with no FIXME. Its NTSC sibling there is 1 021 800, not the
//                 1 022 727 POM2 and everyone else use, which is a second
//                 reason not to treat that block as an oracle.
//   1 017 889 Hz  The crystal divided by 14 (14.250 450 MHz / 14), i.e. the
//                 NTSC board's divider applied to the PAL part. [B] Apple's
//                 French //e manual p. 145 (page image) prints this kind of
//                 figure for phi0, 1.017989 MHz (a digit off: its own Q3,
//                 2.03578 MHz, halves to 1.01789): the rate of 64 cycles of
//                 65, Sather's "primary", not the cycles per second.
//   ~1 015 300 Hz MEASURED on a real PAL //e — "1.0153 MHz on a good 12
//                 digit counter using a 100 ms gating time"
//                 [A] afrb2, applefritter "PAL IIe cassette interface"
//                 (node/33654, post #7 "Scope tests", 2024-02-06).
//   1 015 650 Hz  MEASURED on a real PAL //e rev B, logic analyser, 4 ns
//                 samples — [A] S. Champailler's captures in AccurApple
//                 (gitlab.com/wiz21/accurapple @ 69f45f3, AGPL: only the
//                 numbers are used). composite/tests/logic_ana/lagr/
//                 palhal2.csv, PAL/HAL-PHASE0: 1 015 649.5 Hz averaged over
//                 57 whole lines, with ONE long cycle (16 periods of 14M
//                 instead of 14) exactly every 65 cycles — 912 periods a
//                 line. logic_ana/palhal2.csv (another capture, same name):
//                 1 015 649.8 Hz over 23 lines; logic_ana/palhal.csv,
//                 PAL/HAL-14M: 14 250 350 Hz, x 65/912 = 1 015 650.
//                 Counted again on 2026-12-30 on the public copy at Software
//                 Heritage (origin gitlab.com/wiz21/accurapple.git, revision
//                 6add7ec1, 2025-01-26, older than 69f45f3); GitLab's
//                 repository pages answer 404 since that day. The analyser's
//                 timebase tolerance is not stated there.
//
// So the PAL board's divider is 912 crystal periods a line of 65 cycles
// (64 x 14 + 16: the long cycle), and the nominal crystal gives
// 14 250 450 x 65 / 912 = 1 015 657 Hz. POM2's 1 015 625 (the line rate
// taken as exactly 15 625 Hz) is 25 ppm below the trace and 32 ppm below
// that nominal figure — the board's line rate is 15 625.4 Hz, not 15 625.
//
// Distance from afrb2's counter reading: POM2 +0.032 %, MAME +0.164 %,
// crystal/14 +0.255 %. So that reading
// favours POM2's figure, by 5x over the MAME value cited above ([D], not an
// oracle) — and it also says the PAL board does NOT simply divide its
// crystal by 14, since 14.250 450/14 misses the measurement by the most.
//
// WHAT WE DO NOT KNOW: two //e boards now agree with POM2 — the trace to
// 25 ppm (inside an unstated analyser tolerance), afrb2's counter to 0.03 %.
// Whether the constant should be the nominal 1 015 657 is the open 32 ppm:
// [F] for a given board, settled by a counter with a stated timebase on phi0.
// Both figures exist: [B] Sather, Understanding the Apple IIe p. 3-17 (page
// image) — discrete-oscillator PAL boards use a 14.25045 MHz crystal
// (-> 1 015 657 Hz), and "Apple has developed a hybrid oscillator which is
// used in the Apple IIc ... the export version ... is 14.25 MHz" (-> exactly
// 1 015 625, POM2's figure). The AccurApple trace (14 250 350 Hz) is a
// discrete board. The //c PAL is not measured; Sather puts it on the hybrid.
// A ][ / ][+ on PAL timing takes the same figure. [B] Apple II Reference Manual
// (1979) p. 10 (page image): the 50 Hz "Eurapple" modification "requires the
// installation of a different main crystal". Sather's 50.32 Hz (UtA II p. 3-12,
// page image) keeps the 14.31818 MHz one: jumpers alone. [A] (by report)
// It is marked 14.250450: two taken from European Apple IIs (CVT, applefritter node/33137
// #21, 2023-03-04), which ran at 14.2383-14.2472 MHz in that 7404 oscillator, rebuilt on
// a test board with six different chips: 0.02 to 0.08 % under POM2's figure at 912
// periods a line. [F] A given Europlus. Settled by: a counter on its 14M. Until then,
// expect ~0.13 % drift when diffing a DIX capture against `apple2eefr`, and
// do not move POM2's constant on the strength of that diff.
//
// Separately: POM2's NTSC clock (14.31818/14, the naive divider) is 0.22 %
// FAST — the machine refreshes at 60.05 Hz of host time where a real NTSC
// Apple II gives 59.92 Hz (a guest counts 17 030 cycles a frame either way). The
// two standards are therefore NOT derived on the same basis; PAL is the
// better-founded one. Left as-is because every NTSC-era timing constant, test
// and golden capture in the tree is calibrated against 1 022 727.
//
// `cyclesPerFrame` is the CPU budget the worker runs per tick, and it is ONE
// VIDEO FRAME — 65 × 262 = 17030 NTSC, 65 × 312 = 20280 PAL — paced at
// `frameIntervalNs()` = frame / clock (16 651 560 ns, 19 968 000 ns), so a
// guest sees exactly `cpuClockHz` and the machine refreshes at 60.054 Hz /
// 50.080 Hz. The PAL figure is the real board's (50.081 Hz on the AccurApple
// trace); a real NTSC Apple II runs at 59.92 Hz, because POM2's NTSC clock is
// the 64-of-65 rate, not the long-cycle average (see above). Until 2026-11-07 it was
// round(clock / nominal refresh) — 17045 / 20313 cycles every 16 667 / 20 000
// µs — "intentionally decoupled" from the geometry. The decoupling had a
// cost: each tick ended 15 (NTSC) / 33 (PAL) cycles further into the beam
// than the last, so the phase went round every 19 s / 12.3 s, and once per
// round a tick held TWO frame boundaries and the first of the two frames
// was published and replaced before any vsync could show it — one dropped
// frame per lap, and the live-RAM paint fallback (MemoryVideoLog) read RAM
// at a rolling phase. The worker now also ends each tick ON a frame boundary
// (EmulationController::workerLoop), carrying the last instruction's
// overshoot, so a 1× tick holds exactly one frame. `refreshHz` stays the
// nominal 60 / 50 for what it labels (rewind seconds, CRT decay, the UI).
enum class VideoStandard { NTSC, PAL };

struct VideoTiming {
    VideoStandard standard;
    int  cpuClockHz;          // nominal 6502 clock
    int  scanlinesPerFrame;   // 262 NTSC / 312 PAL — video geometry
    int  cyclesPerScanline;   // 65 both
    int  visibleScanlines;    // 192 both
    int  cyclesPerFrame;      // CPU budget per worker tick = one video frame
    int  refreshHz;           // nominal 60 NTSC / 50 PAL (labels; see frameIntervalNs)
};

inline constexpr VideoTiming POM2_TIMING_NTSC{
    VideoStandard::NTSC, 1022727, 262, 65, 192, 262 * 65, 60 };
inline constexpr VideoTiming POM2_TIMING_PAL{
    VideoStandard::PAL,  1015625, 312, 65, 192, 312 * 65, 50 };

/// Wall-clock length of one `cyclesPerFrame` budget at the standard's clock,
/// rounded to the nanosecond: 16 651 560 ns NTSC, 19 968 000 ns PAL (exact).
/// The worker paces each tick on it, so the CPU runs at `cpuClockHz`.
inline constexpr int64_t pom2FrameIntervalNs(const VideoTiming& t)
{
    return (static_cast<int64_t>(t.cyclesPerFrame) * 1'000'000'000 + t.cpuClockHz / 2)
           / t.cpuClockHz;
}
static_assert(pom2FrameIntervalNs(POM2_TIMING_PAL) == 19'968'000, "PAL tick = 19.968 ms");
static_assert(pom2FrameIntervalNs(POM2_TIMING_NTSC) == 16'651'560, "NTSC tick = 16.65156 ms");

/// The worker's budget for the tick that starts at video cycle `videoNow`:
/// a budget that is a whole number of frames is cut to end ON the frame
/// boundary at or past `budget / 2` from now — absorbing the first tick's
/// arbitrary phase and each tick's 0-6-cycle overshoot, which the tick loop
/// used to throw away. Any other budget (a custom --speed) is returned as is.
/// Pinned by `pal_timing`.
inline constexpr int64_t pom2AlignedTickBudget(int64_t budget, int64_t frameCycles,
                                               uint64_t videoNow)
{
    if (frameCycles <= 0 || budget < frameCycles || budget % frameCycles != 0)
        return budget;
    int64_t toBoundary = budget - static_cast<int64_t>(videoNow % static_cast<uint64_t>(frameCycles));
    if (toBoundary < budget / 2) toBoundary += frameCycles;
    return toBoundary;
}
static_assert(POM2_TIMING_NTSC.cyclesPerFrame ==
              POM2_TIMING_NTSC.scanlinesPerFrame * POM2_TIMING_NTSC.cyclesPerScanline,
              "a 1x tick is one NTSC video frame");
static_assert(POM2_TIMING_PAL.cyclesPerFrame ==
              POM2_TIMING_PAL.scanlinesPerFrame * POM2_TIMING_PAL.cyclesPerScanline,
              "a 1x tick is one PAL video frame");

// ── The shape of the lit rectangle ───────────────────────────────────────
//
// What a ruler finds on a correctly adjusted monitor, which is NOT 4:3 and
// NOT the square-pixel 280:192. Sather derives it for NTSC in
// [B] `Understanding the Apple II` p. 8-28 (page image), § ASPECT RATIO IN THE APPLE DISPLAY,
// and the method is: the broadcast raster is 4:3 over its OWN active
// fractions, and the Apple fills only part of that raster.
//
//   NTSC raster  53.6 us of a 63.6 us line = 84.3 % wide
//                242.5 of 262.5 lines      = 92.4 % high
//                (.843 HD)/(.924 VD) = 4/3  =>  HD/VD = 1.46
//   Apple NTSC   560 of 912 dot periods    = 61.4 % wide  ("remember the
//                                                           long cycle")
//                192 of 262 lines          = 73.3 % high
//                (.614 HD)/(.733 VD) = .838 x 1.46 = 1.225
//
// — "This means the display window is 1.225 times as wide as it is high."
// Its pixels are therefore about 0.84 as wide as they are tall, so `Crt43`
// over-stretches by ~8.8 % and `Square` by ~19 %.
//
// PAL IS POM2'S OWN DERIVATION, NOT SATHER'S — he wrote about an NTSC
// machine and the 1985 PAL figures are not in the book. Same method, with
// the PAL raster's numbers:
//
//   PAL raster   52 us of a 64 us line     = 81.25 % wide
//                ~287.5 of 312.5 lines     = 92 % high
//                => HD/VD = (4/3) x .92/.8125 = 1.510
//   Apple PAL    560 of 912 dot periods    = 61.4 % wide (the SAME 912: the
//                                            PAL crystal was chosen so the
//                                            line still takes 912 periods)
//                192 of 312 lines          = 61.5 % high
//                => (.614/.615) x 1.510 = 1.507
//
// So a PAL Apple's picture is WIDER than its square pixels where an NTSC
// one is much narrower — because 192 lines sit in a 312-line field, which
// is why European machines showed those deep top and bottom borders. The
// PAL number is [F]: a derivation, unverified against any measurement. Its
// raster inputs: [B] ITU-R Rec. BT.470-6 (11/1998) Tables 1-1 and 1-2,
// 625-line systems — line H = 64 us with a line-blanking interval of 12 us
// (+0/-0.3), so 52 us active; field blanking 25 H + a, so 312.5 - 25 =
// 287.5 active lines a field. What would settle the aspect itself is a
// ruler on a Péritel-era monitor showing a known-square test pattern.
constexpr double kSatherNtscWindowAspect = 1.225;   // Sather, printed
constexpr double kPom2PalWindowAspect    = 1.507;   // POM2's derivation

inline constexpr float measuredWindowAspect(VideoStandard standard)
{
    return standard == VideoStandard::PAL
         ? static_cast<float>(kPom2PalWindowAspect)
         : static_cast<float>(kSatherNtscWindowAspect);
}

// The beam rule shared by the soft-switch replay and the video write log: a
// bus access (switch OR store) on horizontal cycle `hpos` first reaches byte
// column `hpos - kVideoAccessColumnOffset` of its line. The scanner fetches
// column c in phi1 of hpos 25 + c, before the CPU's phi2, so an access AT
// 25 + c is one column late — [A] French Touch's MAD EFFECT, code tuned on
// the iron (ruling of 2026-11-08), read by replay in POM2 and not by a
// capture: offsets 21..24 valid,
// 25 not (Apple2Display::frameCycleToPos). One constant, so the two consumers
// cannot drift apart again (bug hunt 2026-11-01: the log used 25).
//
// PRIMARY SOURCE, 2026-11-01 — [B] for where the window OPENS, not for this
// constant (corrected 2026-12-03, below). Sather, *Understanding the Apple IIe*, p. 5-10
// ("TEXT/LORES Scanning", the numbered considerations), says —
//
//     "HBL scanned memory begins $18 bytes before display scanned memory.
//      The HBL base address can be computed from the displayed base address
//      using this Applesoft program sequence:
//          10 HBL = BASE-24
//          20 IF INT(HBL/128)<>INT(BASE/128) THEN HBL = HBL+128"
//
// $18 = 24 is an ADDRESS offset: where the HBL scan starts. Read with the
// rule below that the first HBL address is scanned twice, it puts the
// 40-byte window at hpos 25 — the byte fetched at hpos h is BASE + (h - 25),
// which is kBeamHblCycles (BeamPosition.h). The constant here is one less:
// an access at hpos h first shows at the NEXT fetch. That one-cycle latency
// is not in Sather; it rests on the MAD EFFECT replay above ([A], offsets
// 21..24). The two 24s are equal by coincidence. The same pages give the
// three other rules
// POM2's scanner implements and had only second-hand through MAME/AppleWin
// comments until now:
//
//   * the 128-byte wraparound (step 20 above, and p. 5-11: "Horizontal
//     scanning wraps around at the 128-byte segment boundaries. Example: the
//     address scanned before address $400 is $47F") — `Memory::floatingBus`;
//   * "The first address of HBL is always addressed twice consecutively,
//     because H0-H5 is in the all zero state for two consecutive scans" —
//     which is exactly what `h_state = h_clock - (h_clock > 0)` encodes,
//     mapping h_clock 0 and 1 both to h_state 0;
//   * "During VBL, V3 and V4 are both true... The VBL base addresses are
//     equal to the FIRST 40 base addresses minus eight."
//
// And p. 5-11 confirms the two HIRES address equivalences POM2 ports from
// MAME: "A13 is equivalent to (PAGE2 . 80STORE')'", "A14 is equivalent to
// PAGE2 . 80STORE'", and "VA, VB, and VC are equivalent to A10, A11, and A12
// in HIRES". The book is on archive.org, item Understanding_the_Apple_IIe
// (page-image PDF plus a djvu OCR text); the asimov copy is a 375-page image
// scan with no text layer, so render the page and read it — Table 5.1 and
// Figure 5.5 are PDF pages 116-117 there. The quotations above were re-read
// on the page images of archive.org's Understanding_the_Apple_IIe_text.pdf
// (pp. 116-117, running heads 5-10 and 5-11) on 2026-12-22.
inline constexpr int kVideoAccessColumnOffset = 24;

inline constexpr const VideoTiming& pom2VideoTiming(VideoStandard s)
{
    return s == VideoStandard::PAL ? POM2_TIMING_PAL : POM2_TIMING_NTSC;
}

#endif // POM2_CPU_CLOCK_H
