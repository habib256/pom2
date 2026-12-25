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

// AppleWin-style NTSC composite simulation (CPU-only). A port of AppleWin
// `source/NTSC.cpp::initChromaPhaseTables()` (Sheldon Simms / Tom
// Charlesworth / Michael Pohoreski — GPL v2+) and of the placement and
// table choice of its scanner. AppleWin is another emulator — grade [D]:
// what this file reproduces is AppleWin's picture, not a monitor's. The
// algorithm, the three IIR filters, their coefficients and the YIQ→RGB
// matrix below are ported line for line and cited inline; what POM2 takes
// and what it deliberately does not is the pin table in DEV.md § AppleWin
// NTSC.
//
// Why this replaced the previous gaussian-moving-average approximation:
// the old code computed luma as a narrow gaussian (sigma 1.5) that did
// NOT notch the fs/4 colour subcarrier, so the luma estimate absorbed
// the subcarrier; demodulating `signal - luma` then cancelled the chroma
// inside steady colour fills, leaving only edge fringing (the "almost no
// colour" bug). AppleWin instead band-passes the chroma with a dedicated
// 2-pole IIR and low-passes the luma with a separate one — proper
// luma/chroma separation, which is what actually produces saturated
// artifact colour.
//
// [D] Every `NTSC.cpp:line` below is AppleWin @ d3c98bae (master, 2026-11-29;
// NTSC.cpp unchanged since 3e8054b462).
//
// Pipeline (NTSC.cpp:919-1080). For each (colour phase 0..3, 12-bit signal
// history 0..4095):
//   walk the 12 history bits (oldest first), 2× oversampled, through
//   three cascaded 2-pole IIR filters —
//     initFilterSignal  input low-pass              (NTSC.cpp:1153-1162)
//     initFilterChroma  band-pass @ fs/4 subcarrier (NTSC.cpp:1111-1120)
//     initFilterLuma0/1 luma low-pass               (NTSC.cpp:1125-1148)
//   quadrature-demodulate the chroma (cos→I, sin→Q, single-pole /8
//   smoothing), then YIQ→RGB via the FCC matrix. y0 → "Color Monitor"
//   table, y1 (= luma of signal-minus-chroma, a comb) → "Color TV" table;
//   the newest bit and y1 → the two black-and-white tables (NTSC.cpp:957-967).
// Result: three colour LUTs `[4 phases][4096]` (Monitor, TV, and POM2's own
// saturated one) and two black-and-white `[4096]`, packed RGBA — one lookup
// per output dot at runtime, comparable cost to the MAME LUT path.

#include "AppleWinNtsc.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <vector>

// No fused multiply-add in this file: AppleWin's tables are built without
// one (MSVC x64 does not contract by default), and clang on ARM64 fuses
// `a*b + c` unless told not to — one rounding fewer, a different byte here
// and there. pom2_core is built with -ffp-contract=off for the same reason
// (CMakeLists.txt); the test executables that compile this file directly
// are not, hence the pragmas.
#if defined(__clang__)
#pragma clang fp contract(off)
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

namespace pom2 {

namespace {

constexpr int kPhases   = 4;            // NTSC_NUM_PHASES        (NTSC.cpp:137)
constexpr int kSeqBits  = 12;           // 12-bit signal history
constexpr int kSeqCount = 1 << kSeqBits; // NTSC_NUM_SEQUENCES 4096 (NTSC.cpp:138)

// The arithmetic below is AppleWin's, TYPE FOR TYPE, so the tables come out
// byte for byte (pinned by applewin_ntsc_tables): AppleWin spells pi, the
// angles and every coefficient as FLOAT literals (NTSC.cpp:58-68, 151-170,
// 980-986) and runs the filters in double (`#define real double`, :70). So a
// coefficient is the float nearest the decimal, widened; an angle is
// computed in float and then accumulated in double; the YIQ sum is double,
// clamped as float and scaled by 255 in float. Until 2026-12-05 POM2 used
// double constants throughout: 1182 Monitor and 1591 TV entries were 1/255
// off (pi alone explained all but 3 TV ones — the float coefficients the
// rest).
constexpr float kPiF          = 3.1415926535898f;   // PI        (NTSC.cpp:58)
constexpr float kRad45F       = kPiF * 0.25f;       // RAD_45    (:60)
constexpr float kRad90F       = kPiF * 0.5f;        // RAD_90    (:61)
constexpr float kCycleStartF  = kPiF * 45 / 180.f;  // CYCLESTART = DEG_TO_RAD(45) (:59, :68)

// 2-pole IIR filter coefficients — AppleWin NTSC.cpp:151-170, as floats.
// GAINs are chosen so the low-pass DC gain is unity (4/(gain*(1-a0-a1)) == 1)
// and the chroma band-pass blocks DC.
constexpr float kChromaGain = 7.438011255f;   // CHROMA_GAIN
constexpr float kChroma0    = -0.7318893645f; // CHROMA_0
constexpr float kChroma1    =  1.2336442711f; // CHROMA_1
constexpr float kLumaGain   = 13.71331570f;   // LUMA_GAIN
constexpr float kLuma0      = -0.3961075449f; // LUMA_0
constexpr float kLuma1      =  1.1044202472f; // LUMA_1
constexpr float kSignalGain = 7.614490548f;   // SIGNAL_GAIN
constexpr float kSignal0    = -0.2718798058f; // SIGNAL_0
constexpr float kSignal1    =  0.7465656072f; // SIGNAL_1

// POM2's own saturated variant ("Idealized" in the menu — NOT AppleWin's
// VT_COLOR_IDEALIZED, which is a palette-cell renderer, RGBMonitor.cpp): the
// Monitor luma (y0) with the demodulated chroma amplified, same arithmetic
// as the Monitor table otherwise. Not part of the AppleWin port.
constexpr double kIdealChromaBoost = 1.6;

// Output LUTs: [phase][history12] → packed RGBA (0xAABBGGRR, same convention
// as Apple2Display::frame), and AppleWin's two black-and-white tables
// [history12] (g_aBnWMonitor NTSC.cpp:141, g_aBnwColorTV :143) — the
// newest bit for the Monitor, the filtered luma y1 for the TV.
uint32_t g_hueMonitor [kPhases][kSeqCount];  // y0 luma — "Color Monitor"
uint32_t g_hueColorTV [kPhases][kSeqCount];  // y1 luma — comb  "Color TV"
uint32_t g_hueIdealized[kPhases][kSeqCount]; // POM2 saturated variant
uint32_t g_bnwMonitor [kSeqCount];           // g_aBnWMonitor (the raw bit)
uint32_t g_bnwColorTV [kSeqCount];           // g_aBnwColorTV (y1)
std::atomic<bool> g_initDone{false};

// Calibration knob: extra phase added to CYCLESTART, set by rebuildForPhase()
// so the render tool's phase sweep can pin the column→hue alignment. 0 = the
// faithful AppleWin value. NOT thread-safe; set before concurrent render.
double g_cycleStartOffset = 0.0;

// AppleWin's filter functions keep their x[]/y[] taps in `static` locals,
// i.e. the filter state is NOT reset between the 4096 sequences nor the 4
// phases — it streams continuously through the whole table build. We mirror
// that quirk faithfully by holding one instance of each filter across the
// entire buildPhaseTables() pass (fresh, zero-initialised, per rebuild — the
// canonical "first call" state). NTSC.cpp:1111-1162.
struct Iir2
{
    double x0 = 0, x1 = 0, x2 = 0, y0 = 0, y1 = 0, y2 = 0;

    // Low-pass: numerator (x0 + 2*x1 + x2). initFilterSignal / Luma0 / Luma1,
    // the sum in AppleWin's order (NTSC.cpp:1131, :1145, :1159).
    double lowpass(double z, float gain, float a0, float a1)
    {
        x0 = x1; x1 = x2; x2 = z / gain;
        y0 = y1; y1 = y2; y2 = x0 + x2 + (2.f * x1) + (a0 * y0) + (a1 * y1);
        return y2;
    }
    // Band-pass: numerator (-x0 + x2) — the inverted x0 zero makes it a
    // band-pass centred on fs/4. initFilterChroma (NTSC.cpp:1117).
    double bandpass(double z, float gain, float a0, float a1)
    {
        x0 = x1; x1 = x2; x2 = z / gain;
        y0 = y1; y1 = y2; y2 = -x0 + x2 + (a0 * y0) + (a1 * y1);
        return y2;
    }
};

// clampZeroOne — NTSC.cpp:374-379 (a float).
inline float clampZeroOne(float x) { return x < 0.f ? 0.f : (x > 1.f ? 1.f : x); }

inline uint32_t packRGBA(float r, float g, float b)
{
    // `(uint8_t)(b32 * 255)` — NTSC.cpp:1034-1036: a float product, truncated.
    const auto c = [](float v) { return static_cast<uint32_t>(static_cast<uint8_t>(v * 255)); };
    return 0xFF000000u | (c(b) << 16) | (c(g) << 8) | c(r);
}

// YI'Q' → RGB — NTSC.cpp:980-986 (float coefficients) and :988-994 (the sum
// in double, each channel narrowed to float and clamped).
inline void yiqToRgb(double y, double i, double q, float& r, float& g, float& b)
{
    const double r64 = y + (0.956f * i) + (0.621f * q);
    const double g64 = y + (-0.272f * i) + (-0.647f * q);
    const double b64 = y + (-1.105f * i) + (1.702f * q);
    b = clampZeroOne(static_cast<float>(b64));
    g = clampZeroOne(static_cast<float>(g64));
    r = clampZeroOne(static_cast<float>(r64));
}

// Build every table in one pass, mirroring AppleWin's loop nesting and
// continuous filter state — NTSC.cpp:919-1080.
void buildPhaseTables()
{
    // One filter set, streamed across the whole build (see Iir2 note).
    Iir2 fSignal, fChroma, fLuma0, fLuma1;

    for (int phase = 0; phase < kPhases; ++phase) {
        // phi is seeded once per phase — `(phase * RAD_90) + CYCLESTART`, a
        // FLOAT expression (the macros are float) stored in a double — and
        // accumulates across all 4096 sequences (NTSC.cpp:930). Each sequence
        // advances phi by 24*45° = 1080° ≡ 0° (mod 360°) in exact arithmetic;
        // we keep accumulating to match AppleWin's rounding exactly.
        // (`phase * RAD_90` expands to `phase * PI*0.5f`; scaling by 0.5f
        // is exact, so the grouping below is the same float.)
        double phi = static_cast<double>(phase * kRad90F + kCycleStartF) + g_cycleStartOffset;

        for (int s = 0; s < kSeqCount; ++s) {
            int    t  = s;
            double y0 = 0, y1 = 0, c = 0, I = 0, Q = 0, z = 0;

            for (int n = 0; n < 12; ++n) {
                z = (t & 0x800) ? 1.0 : 0.0;   // oldest history bit first
                t <<= 1;
                for (int k = 0; k < 2; ++k) {  // 2× oversample
                    const double zz = fSignal.lowpass(z, kSignalGain, kSignal0, kSignal1);
                    c  = fChroma.bandpass(zz,        kChromaGain, kChroma0, kChroma1);
                    y0 = fLuma0.lowpass(zz,          kLumaGain,   kLuma0,   kLuma1);
                    y1 = fLuma1.lowpass(zz - c,      kLumaGain,   kLuma0,   kLuma1);
                    c = c * 2.f;
                    I = I + (c * std::cos(phi) - I) / 8.f;
                    Q = Q + (c * std::sin(phi) - Q) / 8.f;
                    phi += kRad45F;
                }
            }

            // ── Black and white — NTSC.cpp:957-967 ───────────────────────────
            // Monitor: the newest bit, unfiltered. TV: the comb luma y1.
            // Written on every phase, as AppleWin does: the last phase's
            // pass is what stays (the filters' state streams on, so the
            // passes differ in the last bit — one TV entry in 4096).
            {
                const float bz = clampZeroOne(static_cast<float>(z));
                g_bnwMonitor[s] = packRGBA(bz, bz, bz);
                const float b1 = clampZeroOne(static_cast<float>(y1));
                g_bnwColorTV[s] = packRGBA(b1, b1, b1);
            }

            const int color = s & 15;
            float r, g, b;

            // ── Color Monitor (luma y0) — NTSC.cpp:988-1037 ─────────────────
            yiqToRgb(y0, I, Q, r, g, b);
            // NTSC_REMOVE_WHITE_RINGING / BLACK_GHOSTING / GRAY_CHROMA all =1
            // (NTSC.cpp:38-40). White (15) → pure white; black (0) → pure
            // black; the two greys (5,10) → fixed neutrals, as floats
            // (NTSC.cpp:998-1032).
            if (color == 15) { r = g = b = 1; }
            if (color == 0)  { r = g = b = 0; }
            if (color == 5)  { r = g = b = static_cast<float>(0x83) / static_cast<float>(0xFF); }
            if (color == 10) { r = g = b = static_cast<float>(0x78) / static_cast<float>(0xFF); }
            g_hueMonitor[phase][s] = packRGBA(r, g, b);

            // ── Color TV (luma y1, comb) — NTSC.cpp:1039-1068 ────────────────
            // The TV table applies only white/black removal, not grey.
            yiqToRgb(y1, I, Q, r, g, b);
            if (color == 15) { r = g = b = 1; }
            if (color == 0)  { r = g = b = 0; }
            g_hueColorTV[phase][s] = packRGBA(r, g, b);

            // ── POM2's saturated variant: Monitor luma, boosted chroma ───────
            yiqToRgb(y0, I * kIdealChromaBoost, Q * kIdealChromaBoost, r, g, b);
            if (color == 15) { r = g = b = 1; }
            if (color == 0)  { r = g = b = 0; }
            g_hueIdealized[phase][s] = packRGBA(r, g, b);
        }
    }
}

} // namespace

void AppleWinNtsc::ensureInitialized()
{
    static std::once_flag initFlag;
    std::call_once(initFlag, [] {
        buildPhaseTables();
        g_initDone.store(true, std::memory_order_release);
    });
}

void AppleWinNtsc::rebuildForPhase(float phaseShiftRadians)
{
    // Reinterpreted for the faithful port: the argument is now an additive
    // offset to CYCLESTART used to pin the column→hue alignment, replacing
    // the old gaussian decoder's free-floating demod phase. The render
    // tool's sweep finds the value that matches the MAME reference hues.
    g_cycleStartOffset = static_cast<double>(phaseShiftRadians);
    buildPhaseTables();
    g_initDone.store(true, std::memory_order_release);
}

const uint32_t* AppleWinNtsc::colourTable(SubMode mode)
{
    ensureInitialized();
    return (mode == SubMode::Tv)        ? &g_hueColorTV[0][0]  :
           (mode == SubMode::Idealized) ? &g_hueIdealized[0][0]
                                        : &g_hueMonitor[0][0];
}

const uint32_t* AppleWinNtsc::bnwTable(SubMode mode)
{
    ensureInitialized();
    return mode == SubMode::Tv ? g_bnwColorTV : g_bnwMonitor;
}

// Placement. AppleWin starts writing each line `kLead` pixels left of the
// picture's first dot whenever the line goes through a FILTERED table — TV
// always, the Monitor when the line has colour — so that the luma the
// filters deliver late lands on the dots it came from
// ([D] NTSC.cpp:766-769 updateVideoScannerAddress, GH#341, @ d3c98bae), and
// it feeds the scanner two more samples past the line's end
// (NTSC.cpp:686-711 updateVideoScannerHorzEOL: the last column's pixel, then
// 0 — for every 7 MHz mode and for POM2's 14 MHz stream, which has no
// one-dot data delay, both are 0) so the last column's tail is decoded too.
// So output dot x is the table's answer for the history ending at sample
// x + kLead. AppleWin's black-and-white MONITOR lines go through the raw bit
// (g_aBnWMonitor, NTSC.cpp:957-961), which has no delay, and are not
// shifted. Measured on these tables (applewin_ntsc_tables): the 50 %
// point of a lit run's edges then falls within half a dot of the dot
// stream's in every sub-mode.
//
// AppleWin moves its 14 MHz modes (DHGR, DLGR, 80-column text) one more
// pixel left (NTSC.cpp:776-784, GH#555) to undo the one-dot data delay it
// gives them (`bits = (bits << 1) | g_nLastColumnPixelNTSC`, NTSC.cpp:1405,
// :1810), which is what turns their colour phase by one. POM2 has no such
// delay — its 14 MHz stream sits on the 7 MHz grid and the phase is turned
// by `phaseOffset` instead (MAME's rotl4 absX+1) — so the shift that
// cancels it does not apply: with kLead alone a DHGR or 80-column dot lands
// where AppleWin's does, relative to its hi-res. AppleWin's DLGR has no data
// delay and still takes the extra pixel (NTSC.cpp:1478-1515), one dot left
// of its own DHGR; POM2 does not follow that — its DLGR is placed and phased
// as its DHGR is (Apple2Display.cpp paintLoResDouble).
void AppleWinNtsc::renderLine(const uint8_t* src,
                              uint32_t*      dst,
                              int            w,
                              SubMode        mode,
                              int            phaseOffset,
                              uint64_t       noColour,
                              uint64_t       rawCols)
{
    ensureInitialized();

    const uint32_t (*lut)[kSeqCount] =
        (mode == SubMode::Tv)        ? g_hueColorTV  :
        (mode == SubMode::Idealized) ? g_hueIdealized
                                     : g_hueMonitor;
    const bool tv = mode == SubMode::Tv;

    const int phase = phaseOffset & 3;
    auto sample = [&](int n) -> uint32_t { return (n < w && src[n]) ? 1u : 0u; };
    uint32_t hist = 0;
    for (int n = 0; n < kLead; ++n) hist = ((hist << 1) | sample(n)) & 0x0FFFu;
    for (int x = 0; x < w; ++x) {
        const int n = x + kLead;
        hist = ((hist << 1) | sample(n)) & 0x0FFFu;
        // A column with no colour (the burst model's answer, Apple2Display):
        // AppleWin's black-and-white table, as its scanner switches to for a
        // line with no burst (NTSC.cpp:605-629) — the TV's filtered luma on
        // the same history, the Monitor's raw dot where it stands.
        const int col = x / 14;
        if (col < 64 && (((noColour | rawCols) >> col) & 1u)) {
            const bool rawDot = !tv || ((rawCols >> col) & 1u);
            dst[x] = rawDot ? g_bnwMonitor[src[x] ? 1u : 0u] : g_bnwColorTV[hist];
            continue;
        }
        dst[x] = lut[(n + phase) & 3][hist];
    }
}

void AppleWinNtsc::renderFrame(const uint8_t* src,
                               uint32_t*      dst,
                               int            w, int h,
                               SubMode        mode,
                               int            phaseOffset,
                               const uint8_t* rowPhase,
                               const uint64_t* noColour,
                               const uint64_t* rawCols)
{
    auto phaseOf = [&](int y) { return rowPhase ? int(rowPhase[y]) : phaseOffset; };
    auto maskOf  = [&](int y) { return noColour ? noColour[y] : uint64_t{0}; };
    auto rawOf   = [&](int y) { return rawCols ? rawCols[y] : uint64_t{0}; };
    if (mode != SubMode::Tv) {
        for (int y = 0; y < h; ++y)
            renderLine(src + static_cast<size_t>(y) * w,
                       dst + static_cast<size_t>(y) * w, w, mode, phaseOf(y), maskOf(y), rawOf(y));
        return;
    }
    // Tv sub-mode: AppleWin draws every Apple scanline twice and makes the
    // in-between output line 50 % this line + 50 % the previous Apple line
    // (NTSC.cpp:534-551 updateFramebufferTVDoubleScanline, GH#650) — a
    // VERTICAL blend inside one frame, not phosphor persistence, over
    // whatever table each line went through, black-and-white included. POM2
    // shows one row per Apple line and leaves scanlines to the CRT pass, so
    // the row is the mean of AppleWin's pair for it: 3/4 this line + 1/4 the
    // previous. The line above the picture is the black border (AppleWin's
    // row above VIDEO_SCANNER_Y_DISPLAY 0), so line 0 blends with black too.
    // A `rawCols` column is not blended: it is the raw dot a card's text
    // colours are painted on (Apple2Display::renderAppleWinFrame).
    std::vector<uint32_t> prev(static_cast<size_t>(w), 0xFF000000u);
    std::vector<uint32_t> raw(static_cast<size_t>(w));
    for (int y = 0; y < h; ++y) {
        const uint64_t rc = rawOf(y);
        renderLine(src + static_cast<size_t>(y) * w, raw.data(), w, mode, phaseOf(y), maskOf(y), rc);
        uint32_t* dl = dst + static_cast<size_t>(y) * w;
        for (int x = 0; x < w; ++x) {
            const uint32_t cur = raw[static_cast<size_t>(x)], p = prev[static_cast<size_t>(x)];
            if (x / 14 < 64 && ((rc >> (x / 14)) & 1u)) { dl[x] = cur; continue; }
            uint32_t out = 0xFF000000u;
            for (int sh = 0; sh < 24; sh += 8) {
                const uint32_t c = (cur >> sh) & 0xFFu, q = (p >> sh) & 0xFFu;
                out |= ((3u * c + q + 2u) >> 2) << sh;
            }
            dl[x] = out;
        }
        prev.swap(raw);
    }
}

} // namespace pom2
