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

// Hard ceiling for the per-frame worker cycle budget (turbo), shared by the
// CLI `--speed` clamp and the AI server's POST /speed. ~2 M ≈ 117× realtime
// covers every legitimate turbo use; an unbounded budget freezes the UI for
// seconds per frame while the worker holds the state lock, and stop()'s park
// guarantee relies on bounded frames.
inline constexpr int POM2_MAX_CYCLES_PER_FRAME = 2'000'000;

// ── The IWM's own clock ─────────────────────────────────────────────────
//
// The Integrated Wozniak Machine does not run on the CPU clock. On a //c /
// //c+ it is wired to 7M, 14.31818 MHz / 2 = 7.159 MHz ([B] Apple IIc Technical Reference, 2nd ed.,
// p. 326, pin 24): seven ticks per CPU cycle, eight in the long cycle that ends each video line (p.
// 375), so 456 a line. POM2 counts seven everywhere, 0.22 % low, on the drive's side as well.
// MAME's window constants (28 / 14 / 36 / 18 ticks) are in the same unit.
//
// It matters only for the 3.5" Sony drive. A 5.25" bit cell is 4 µs ≈ 4 CPU
// cycles, enough samples to place a window edge; a Sony cell is 2 µs = 2.02
// CPU cycles, so a resync on a CPU-cycle boundary is half a cell out. Clocked
// in CPU cycles, ~4 address fields a revolution and no complete sector decode,
// against 12/12 with no IWM in the path (`tests/sony35_iwm_read_path_test.cpp`).
//
// So `IWMDevice`'s state-machine clock and `Sony35Drive`'s flux timeline are
// both in these ticks. Everything crossing back out to the rest of POM2 —
// `tick()`, snapshots, the sound sinks — stays in CPU cycles.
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
// ── Which PAL clock: do NOT "fix" 1 015 625 toward MAME ─────────────────
//
// [B] Sather, `Understanding the Apple II` (1983), p. 3-3, Table 3.1 p. 3-4,
// p. 3-12, p. 8-28 (page images): a line is 65 CPU cycles and 912 periods of
// 14M, 64 cycles of 14 plus one "long cycle" of 16. 1.0227 MHz is the rate of
// 64 cycles of 65; "the number of machine cycles per second" is 1.0205 MHz.
// PAL here is that average: 15 625 Hz x 65 (912 x 15 625 = 14.25 MHz).
// [A] Two real PAL //e: 1 015 650 Hz on a logic analyser (S. Champailler,
// gitlab.com/wiz21/accurapple @ 69f45f3), ~1 015 300 Hz on a counter (afrb2,
// applefritter node/33654 post #7, 2024-02-06).
// [D] MAME's 1 016 966 (apple2e.cpp:1485 @ mame0289) is its NTSC figure, 0.13 %
// high, scaled by the crystals; 14.25045 / 14 = 1 017 889 ignores the long
// cycle. Diff a DIX capture against `apple2eefr`, never the NTSC-only
// `apple2ee`, and expect ~0.13 % drift.
// [B] Sather, Understanding the Apple IIe p. 3-17 (page image): discrete PAL
// boards use a 14.25045 MHz crystal (1 015 657 Hz), the export hybrid
// oscillator (Apple IIc) 14.25 MHz (1 015 625). [F] Which a given board runs
// at, a //c PAL and a Europlus (a ][ on PAL timing takes the same figure)
// included. Settled by: a counter with a stated timebase on phi0 or 14M.
//
// NTSC is NOT the same kind of number: 1 022 727 is the 64-of-65 rate, 0.22 %
// above the average 1 020 484. So NTSC refreshes at 60.05 Hz against a real
// 59.92, and its cycles→seconds conversions (audio queues, SSI263 phonemes,
// the cassette) run 0.22 % fast. Kept: inaudible, every NTSC constant, test
// and golden capture is calibrated on it, and the emulated beam counts
// 65 × 262 cycles, not this.
// Detail: docs/dev/clock-threading.md § CpuClock: provenance of the PAL and NTSC clock constants
//
// `cyclesPerFrame` is the worker's budget per tick, ONE VIDEO FRAME (17030 /
// 20280), paced at `frameIntervalNs()` = frame / clock, so a guest sees exactly
// `cpuClockHz` and the refresh is 60.054 / 50.080 Hz (50.081 on the AccurApple
// trace). A whole-frame budget ends each tick ON a frame boundary
// (EmulationController::workerLoop), carrying the last instruction's overshoot,
// so a 1x tick holds exactly one frame. Do not decouple the budget from the
// geometry: round(clock / refresh), 17045 / 20313 cycles every 16 667 / 20 000
// µs, ends each tick 15 (NTSC) / 33 (PAL) cycles further into the beam, so the
// phase goes round every 19 s / 12.3 s. Once a lap a tick holds TWO frame
// boundaries and the first frame is replaced before any vsync shows it, and the
// live-RAM paint fallback (MemoryVideoLog) reads RAM at a rolling phase.
// `refreshHz` is the nominal 60 / 50, a label (rewind seconds, CRT decay, UI).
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
/// arbitrary phase and each tick's 0-6-cycle overshoot. Any other budget (a
/// custom --speed) is returned as is.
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
// one is much narrower: 192 lines sit in a 312-line field, which is
// why European machines showed deep top and bottom borders. The PAL number is
// [F]: a derivation, unverified against any measurement. Its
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
// capture: offsets 21..24 valid, 25 not (Apple2Display::frameCycleToPos). One
// constant for both consumers, so they cannot drift apart.
//
// [B] Sather, *Understanding the Apple IIe*, p. 5-10 ("TEXT/LORES Scanning"),
// gives where the window OPENS, not this constant: "HBL scanned memory begins
// $18 bytes before display scanned memory." $18 = 24 is an ADDRESS offset;
// with the first HBL address scanned twice it puts the 40-byte window at hpos
// 25 (kBeamHblCycles, BeamPosition.h): the byte fetched at hpos h is
// BASE + (h - 25). The constant here is one less: an
// access at hpos h first shows at the NEXT fetch, a latency that is not in
// Sather and rests on the MAD EFFECT replay. The two 24s are a coincidence.
// The same pages give the scanner rules of `Memory::floatingBus`:
//   * "HBL = BASE-24", then +128 if that left BASE's 128-byte segment (p.
//     5-11: "the address scanned before address $400 is $47F");
//   * "The first address of HBL is always addressed twice consecutively,
//     because H0-H5 is in the all zero state for two consecutive scans":
//     `h_state = h_clock - (h_clock > 0)`;
//   * "During VBL, V3 and V4 are both true... The VBL base addresses are
//     equal to the FIRST 40 base addresses minus eight";
//   * HIRES (p. 5-11): "A13 is equivalent to (PAGE2 . 80STORE')'", "A14 is
//     equivalent to PAGE2 . 80STORE'", "VA, VB, and VC are equivalent to A10,
//     A11, and A12 in HIRES".
// Read on the page images of archive.org, item Understanding_the_Apple_IIe,
// Understanding_the_Apple_IIe_text.pdf pp. 116-117 (2026-12-22), with Table
// 5.1 and Figure 5.5; the asimov scan (375 pages) has no text layer. The
// scanner against Sather's printed maps: docs/dev/memory-soft-switches.md § Soft switches: $C0xx, IOUDIS, VBLINT, Apple keys
inline constexpr int kVideoAccessColumnOffset = 24;

inline constexpr const VideoTiming& pom2VideoTiming(VideoStandard s)
{
    return s == VideoStandard::PAL ? POM2_TIMING_PAL : POM2_TIMING_NTSC;
}

#endif // POM2_CPU_CLOCK_H
