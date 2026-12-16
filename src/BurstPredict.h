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

// What POM2's monitor models PREDICT a tester answers on the //e calibration
// disk's quick test (docs/calibration_disk.md, group G "TEXT BAND"). One
// concern: a quick-test screen (a band of TEXT lines above the exit line 96,
// thrown at given hpos) -> the burst frame the disk's kernel makes -> the
// answer a monitor following the model would give, classified the way the
// tester is asked. The host side of the quick test: pom2_burst_predict and
// tools/calibration/decode_burst.py turn a tester's code into the answers
// that disagree with the model, and look for constants that agree.
//
// Nothing here is a measurement: it runs ColourBurst.h (the Apple's side,
// its grades) and BurstMonitor.h (the monitors, theirs). A tester's answer is
// grade A for THAT unit of THAT monitor, read by eye (decode doc § From a
// code to a corrected POM2): one unit is not the model.

#ifndef POM2_BURST_PREDICT_H
#define POM2_BURST_PREDICT_H

#include "BurstMonitor.h"
#include "ColourBurst.h"

namespace pom2::calib {

/// One quick-test screen (the disk's schedule, spec v2; every hpos is POM2's,
/// the cycle of the bus access, and a NEGATIVE hpos h is hpos 65+h of the
/// line before). The band is TEXT lines bottom-n .. bottom-1; with bottom 96
/// line 96 is the exit line (TEXT OFF at e), with bottom 192 the base state
/// thrown at line 192 is the exit. `kept`: "BURST KEPT" (TEXT off at g, on at
/// t on every band line after the first) instead of "FULL TEXT" (TEXT on
/// once, at the band's first line). `entryBefore`: the first band line's
/// TEXT goes on at g (that line's burst lost) — a FULL screen with it is a
/// run of exactly n burst-less lines. `k`: lines 96..96+k-1 blacked out.
/// `fringe`: the screen asks about colour fringes on the band, not about the
/// picture's colour.
struct BandScreen {
    int  n = 0;
    bool kept = false;
    int  g = 11, t = 20;
    bool entryBefore = false;
    int  k = 0;
    bool fringe = false;
    int  e = 2;          ///< the exit line's TEXT OFF hpos
    int  bottom = 96;    ///< 96, or 192: the band ends at line 191
};

enum class Model { Jvc, Philips, Ntsc };

/// The PAL monitors' fitted constants, varied together (BurstMonitor.h).
struct Tuning {
    PalDecoderTuning pal;
    PhilipsTuning    philips;
};

// ── Answer values (the code's, format version 3) ─────────────────────────
// Colour question, one byte packed from the disk's two steps: WHERE the
// colour is disturbed, then WHAT is seen there.
//   0..239   a marker: the first normal line is 96+L (L 0..59), v = L*4 + WHAT
//   240..243 all of the bars below the band disturbed (the strip above in
//            colour), 240 + WHAT
//   244..247 the whole screen, the strip above the band too, 244 + WHAT
//   248 all in colour; 249 WHERE not sure; 250 not answered.
inline constexpr int kWhatGrey    = 0;
inline constexpr int kWhatHues    = 1;   ///< wrong hues
inline constexpr int kWhatBoth    = 2;   ///< grey and wrong hues
inline constexpr int kWhatNotSure = 3;
inline constexpr int kAnsMarkerLast = 239;
inline constexpr int kAnsBelow      = 240;
inline constexpr int kAnsWhole      = 244;
inline constexpr int kAnsAllColour  = 248;
inline constexpr int kAnsNotSure    = 249;   ///< WHERE not sure
inline constexpr int kAnsSkipped    = 250;
inline constexpr int kMarkerLines   = 60;    ///< L 0..59
// Fringe question (3 bits).
inline constexpr int kFringeNone    = 0;
inline constexpr int kFringeSlight  = 1;
inline constexpr int kFringeStrong  = 2;
inline constexpr int kFringeNotSure = 3;
inline constexpr int kFringeSkipped = 4;

/// WHERE of a packed colour answer.
enum class Where { Marker, Below, Whole, AllColour, NotSure, Skipped, Invalid };
inline Where whereOf(int v)
{
    if (v >= 0 && v <= kAnsMarkerLast) return Where::Marker;
    if (v >= kAnsBelow && v < kAnsWhole) return Where::Below;
    if (v >= kAnsWhole && v < kAnsAllColour) return Where::Whole;
    if (v == kAnsAllColour) return Where::AllColour;
    if (v == kAnsNotSure) return Where::NotSure;
    if (v == kAnsSkipped) return Where::Skipped;
    return Where::Invalid;
}
/// WHAT of a disturbed answer (Marker, Below, Whole); -1 otherwise.
inline int whatOf(int v)
{
    const Where w = whereOf(v);
    return (w == Where::Marker || w == Where::Below || w == Where::Whole) ? v & 3 : -1;
}
/// L of a marker answer (the first normal line is 96 + L); -1 otherwise.
inline int markerOf(int v) { return whereOf(v) == Where::Marker ? v >> 2 : -1; }

inline constexpr int kExitLine     = 96;    ///< the band's exit line (bottom 96)
inline constexpr int kJudgedFirst  = 96;    ///< the bars' first line (before k)
inline constexpr int kJudgedLast   = 155;   ///< the judged picture's last line
inline constexpr int kStripFirst   = 34;    ///< the colour strip above the band
inline constexpr int kStripLast    = 38;
/// Lines either side within which a marker agrees with the model's: a line
/// read by eye on a CRT.
inline constexpr int kLineTolerance = 4;

/// True when the screen is one the disk can make (n 0..60, g and e -2..16,
/// t 14..24 and t >= g + 4, k 0..16, bottom 96 or 192).
bool validScreen(const BandScreen& s);

/// The frame's TEXT edges as the disk's kernel throws them (TEXT off at the
/// frame start; line 192 throws TEXT OFF at min(g, e) every frame), through
/// computeColourBurst (the //e's rules).
ColourBurstFrame bandFrame(const BandScreen& s, int scanlines);

/// The answer a monitor following the model gives: a packed colour answer
/// (0..248) or, for a fringe screen, kFringeSlight ("some") or kFringeNone.
/// PAL 312 lines for Jvc / Philips, NTSC 262 lines (the NTSC killer).
/// `tuning` varies the PAL models' constants; nullptr runs the constants.
/// Colour: judged bars J = 96+k .. 155 (bottom 192: 96 .. min(155,
/// bottom-n-1), the lines above the band), strip S = 34..38. A line is
/// normal at gain >= 0.5 and v >= 0.5, inverted at gain >= 0.5 and
/// v <= -0.5, grey otherwise. WHERE: no line of J other than normal: 248;
/// J's last line not normal: whole screen if S has such a line, else all
/// below; else the marker L = the last such line + 1 - 96. WHAT over those
/// lines of J (and S for the whole screen): grey only, inverted only, both.
/// `invertedLines`, when given, receives the number of inverted lines that
/// WHAT counted (answersAgree's one-line rule).
/// Fringe, PAL: "some" when most of the band's text lines after the first
/// (the first when n = 1) keep colour (gain >= 0.5) with the Apple's
/// luminance trap out (LineBurst::trap false: the dots reach the decoder).
/// Fringe, NTSC: the trap is ignored — the NTSC //e has none ([B] Sather,
/// Understanding the Apple IIe, p. 8-19 and Fig. 8.6: the gated 3.56 MHz trap
/// is on the PAL board), so any text line in colour carries its fringes.
int predictAnswer(const BandScreen& s, Model m, const Tuning* tuning = nullptr,
                  int* invertedLines = nullptr);

/// Colour (packed values): the same WHERE, a marker within kLineTolerance,
/// a marker L <= kLineTolerance agreeing with "all in colour" (the model's
/// one R-Y-cancelled line after a single burst-less line is a hue shift on
/// one line, not a band). WHAT is compared only when both sides are
/// disturbed and the human's is not "not sure": equal — except that a model
/// "both" whose inverted part is ONE line (`modelInvertedLines` == 1, from
/// predictAnswer; -1 = not known) also agrees with "grey": a one-line hue
/// shift is easily missed. A human WHERE "not sure" / "not answered" is not
/// compared (true). Fringe: 1 and 2 both agree with "some"; 3 and 4 are not
/// compared.
bool answersAgree(const BandScreen& s, int human, int model, int modelInvertedLines = -1);

/// The facts tests/colour_burst_test.cpp pins for that monitor's model that
/// come from a real monitor ([A] photographs for the JVC, [D] the CM8802
/// author's real-CRT checks for the Philips), checked with `t`. `failed`,
/// when given, receives the first fact that fails (a static string). A fit
/// may move a constant only where these still hold. NTSC: no fact, true.
bool pinnedFactsHold(const Tuning& t, Model m, const char** failed = nullptr);

// ── The tunable constants, by name ────────────────────────────────────────

struct TuningParam {
    const char* name;      ///< the constant's name in BurstMonitor.h
    Model       model;
    double      lo, hi;    ///< the fit's search box — a bound of the search, not a claim
    bool        integer;
};
/// Every constant a fit may move, JVC then Philips.
int tuningParamCount();
const TuningParam& tuningParam(int i);
/// Index of a name ("kOn", or "On" without its k), -1 if none.
int findTuningParam(const char* name);
double getTuningParam(const Tuning& t, int i);
void   setTuningParam(Tuning& t, int i, double v);
/// Ordering rules the search keeps (the killer's hysteresis: off <= on).
bool tuningConsistent(const Tuning& t);

} // namespace pom2::calib

#endif // POM2_BURST_PREDICT_H
