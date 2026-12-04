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

// What a colour MONITOR does with the burst the Apple sends on each line
// (ColourBurst.h is the Apple's side). One concern: the monitor's burst-
// gated circuits, line by line — the NTSC killer, and the PAL decoder's
// H/2 identification, its PAL switch and its killer — and what they leave
// of each visible line's chroma. Nothing here knows a program or a picture:
// it reads the burst record and runs the circuits. Every constant a
// measurement could move is here, graded.
//
// The monitor is modelled in STEADY STATE: the circuits run over the frame
// three times before the answer is read on a fourth, i.e. the monitor is
// assumed to have seen this frame's burst on the frames before. Exact for an
// effect a program repeats every frame, and a re-render of one frame (60 Hz
// UI over 50 Hz PAL) stays byte-identical. The transient of a mode change,
// a few frames on real iron, is not modelled. [F] settled by: a video
// capture of a real monitor across a TEXT -> graphics switch.

#ifndef POM2_BURST_MONITOR_H
#define POM2_BURST_MONITOR_H

#include "ColourBurst.h"
#include "CpuClock.h"

#include <array>
#include <cstdint>

namespace pom2 {

/// What the monitor leaves of one visible line's chroma.
enum class LineChroma : uint8_t {
    Normal     = 0,   ///< colour as usual
    Killed     = 1,   ///< colour killer active: luminance only
    VInverted  = 2,   ///< PAL: the decoder's switch out of step, R-Y negated
    VCancelled = 3,   ///< PAL: the delay line averaged an in-step and an
                      ///< out-of-step line — R-Y cancels, B-Y stays
    Reduced    = 4,   ///< PAL: colour coming back, chroma partly restored
};

/// The same answer as numbers, for pipelines that scale chroma: `gain` the
/// chroma amplitude (0 killed, 1 full; above 1 where the PAL monitor's A.C.C.
/// raised it after weak bursts — the code stays Normal), `v` the R-Y factor after the PAL
/// delay line (+1, 0, -1), `relative` the R-Y factor of this line alone
/// before the delay line (+1 / -1; 0 when killed).
struct LineColour {
    float  gain     = 1.0f;
    float  v        = 1.0f;
    int8_t relative = 1;
};

/// NTSC: the AppleColor Composite Monitor IIe killer.
/// [D] GSSquared @ e569985e, AppleColorKiller.hpp:21-77 — hysteresis fitted
///     by its author to photographs of an NTSC //e on an AppleColor monitor
///     (its issues #217, #223: "100 full-burst lines then text: color holds
///     131 lines"; a box of graphics after text gets colour ~12 lines in).
///     The gate sees only the 3rd and 4th burst states (hpos 15-16); each
///     line adds 4 per gated state, a line with no gated state takes 5; on
///     above 96, off below 60, capped at 716. An isolated burst-less line
///     therefore keeps its colour.
/// [F] Other NTSC monitors differ. Settled by: the same photographs on a
///     second monitor model.
struct NtscColourKiller {
    static constexpr int kGateFirst = 2;            // window positions 2,3
    static constexpr int kPerCycle  = 4;
    static constexpr int kDecay     = 5;
    static constexpr int kOnLevel   = 24 * kPerCycle;
    static constexpr int kOffLevel  = 15 * kPerCycle;
    static constexpr int kMaxLevel  = 179 * kPerCycle;

    bool colour = false;
    int  level  = 0;

    bool observe(const LineBurst& b);
};

/// PAL: a TDA3560-class decoder ([B] Philips data book 1986, TDA3560 pins 2,
/// 5, 6, 8: the burst is keyed by the sandcastle "just after the sync
/// pulse", ~4 us — the Apple's whole window, hpos 13-16; identification is a
/// synchronous H/2 detector on a 330 nF capacitor; "when the colour killer
/// is active, the saturation control voltage is reduced to a low level ...
/// Colour switch-on can be delayed by proper choice of the time constant for
/// the saturation control setting circuit"; saturation is linear in a 2-4 V
/// control range; the PAL switch is a bistable stepped every line and set by
/// the identification; the delay line averages each line with the one
/// before. The A.C.C. is "synchronous detection of the burst signal followed
/// by a PEAK detector" — see the A.C.C. block below.)
///
/// Per line: the PAL switch steps; the Apple's switch steps once per
/// CLRGATE' fall (ColourBurst.h), so `relative` — the decoder's phase
/// against the picture's — flips on a line with an even number of falls.
/// The H/2 detector reads the burst's R-Y swing (LineBurst::ident) against
/// `relative` into a one-pole integrator; when it goes below -kFlip the
/// bistable is corrected (and the reading turns positive); the killer acts
/// below kOff and releases above kOn. Killing drops the saturation voltage at
/// once; releasing lets it climb back over kSatRampLines, and chroma only
/// shows above kSatThreshold of the way (the 2 V floor of the control range):
/// colour returns several lines after the burst, all at once. The picture's
/// R-Y comes out as (relative + the previous line's) / 2.
///
/// [A] Real PAL //e + JVC TM-1010PN, photographs, 2026-11-28 (private test
///     program), all fitted together:
///     - 2-state bursts on every line: the killer acts (ident ~+0.013);
///     - 1-state bursts: R-Y negated (ident ~-0.089 sets the bistable the
///       wrong way, colour kept; orange shows green, blue pink);
///     - 3-state bursts: normal (ident ~+0.20);
///     - the killer is per line: after a run of 2-state lines, full bursts
///       bring colour back 7 +- 1 lines later (a flat grey band, then a
///       ~2.5-line rise); after a run of 1-state lines the negated colour
///       lasts ~3 lines, then ~12 lines of grey, then normal colour.
/// [A] Same machine and monitor, photographs of 2026-12-02 (five-bar test
///     picture, CHROMA at its centre detent), the burst changed 16 lines
///     before the first visible line, on every line to the bottom:
///     - 2-state bursts: the first visible line is already grey — the killer
///       acts within 16 lines of the full bursts stopping (that 15 would not
///       suffice is the program's author's figure, not a photograph [F]; the
///       model has one line to spare);
///     - 1-state bursts: grey down to visible line 8, the negated colour
///       rises over lines 9-12 and stays to the bottom — killed by line 16,
///       colour back at ~25, full at ~28.
///     Refitted on all of it on 2026-12-02 (the integrator was 9 lines and
///     the thresholds 0.02 / 0.03, which took 36 lines to kill: the top 20
///     lines of such a picture stayed in colour). Residuals (chroma half-rise
///     on both sides): -1.7 lines on the 1-state return, +0.7..+1.3 on the
///     7-line band; after 1-state lines the negated colour ends at once
///     where the photographs hold it 2.4-3.9 lines, and normal colour is
///     back 4.5-5.6 lines early (the first fit: 1-2). No set of these six
///     does better on all of it at once. DEV § Colour burst per scanline.
/// [F] The values themselves are the IC's internal currents and external
///     RCs, which the JVC's schematic would give (its service manual was not
///     found; the decoder IC is unidentified). AccurApple's whole-frame killer
///     (gfx_tv3.rs @ 15ed7739, fitted to a Philips CM8802) is a different
///     monitor: this one's killer is per line. AppleWin @ 0aee064a (colour
///     off at once on 50 Hz) likewise.
struct PalDecoder {
    static constexpr float kIdentLines     = 6.0f;    ///< integrator time constant, lines
    static constexpr float kFlip           = 0.06f;   ///< bistable corrected below -kFlip
    static constexpr float kOn             = 0.05f;   ///< killer releases above
    static constexpr float kOff            = 0.04f;   ///< killer acts below
    static constexpr float kSatRampLines   = 10.0f;   ///< saturation recovery, lines
    static constexpr float kSatThreshold   = 0.70f;   ///< chroma starts this far up

    /// The A.C.C. (added 2026-12-02; independent of the constants above).
    /// [B] TDA3560 (Philips data book 1986) pin 5: "The A.C.C. is obtained by
    ///     synchronous detection of the burst signal followed by a peak
    ///     detector", 2.2 uF on that pin; pin 8: the burst key "should be
    ///     about 4 us for proper A.C.C. operation" — what the detector reads
    ///     depends on how much of the key the burst fills; control range
    ///     > 30 dB. A burst shorter than the key reads weaker, the peak held
    ///     from the last full bursts leaks away, and the chroma gain climbs.
    /// [A] Real PAL //e + JVC TM-1010PN, photographs of 2026-12-02 (five-bar
    ///     test picture, private), 1-state bursts from 16 lines above the
    ///     picture to its bottom: the chroma is not flat but RISES down the
    ///     picture — through the monitor's RGB clipping, a gain of ~1.0-1.1
    ///     at visible line 14-18, ~1.3-1.6 at line 51-54, ~1.9-2.2 at line
    ///     84 and ~2.2 from line ~150 to the bottom (the orange and violet
    ///     bars; DEV § PAL colour encoder) — while the same bars on full
    ///     bursts are flat. Cross-colour cannot do this: it has no mean over a
    ///     bar and is the same on every line (DEV).
    /// [F] The detector's own charge time (kAccDetectStates: a 1-state burst
    ///     reads 0.455 of a full one, the floor the bottom of the picture
    ///     settles on), the peak detector's leak and the loop's filter (the
    ///     ramp) — fitted to that ramp, rms 0.17 in gain. The detector's axis
    ///     is taken as B-Y (the burst's constant part; R-Y is the switch's).
    ///     Settled by: the JVC's decoder IC and its pin-5 network, or a
    ///     photograph series with bursts of 2 and 3 states and no killer.
    /// [A] Same machine and monitor, photographs of 2026-12-04 (the five-bar
    ///     picture with full bursts, then with 3-state bursts from 16 lines
    ///     above it; read on the bars' reflection in the bezel, which shows
    ///     the top of the picture unclipped, white equal in both): orange and
    ///     blue keep their hue within 1 degree (green -8, violet -2 +- 6);
    ///     chroma x0.88 / 0.80 / 0.92 / 0.79 and luminance x1.16 / 1.17 /
    ///     1.28 / 1.21 in the camera's values. The luminance is the Apple's
    ///     trap being out (TEXT stood at sync: the stripes through the tube's
    ///     gamma), and with it accounted for the chroma GAIN is 1.0 +- 0.15
    ///     — the model gives 1.03-1.06 there. So a 3-state burst is a normal
    ///     picture, as fitted; the detector's 0.90 for three states is
    ///     neither confirmed nor contradicted (it would show as x1.11 at the
    ///     bottom, where the tube is over-exposed on these photographs).
    ///     The FALL is immediate: a peak detector charges at once ([B] the
    ///     pin-5 note above), so full bursts after weak ones give a gain of
    ///     exactly 1 on their first line. [F] No photograph constrains how
    ///     fast the gain comes down (every picture taken has its weak bursts
    ///     to the bottom of the screen); an instant fall is the reading of a
    ///     peak detector, not a measurement.
    static constexpr float kAccDetectStates = 2.0f;    ///< detector charge time, burst states
    static constexpr float kAccPeakLines    = 110.0f;  ///< peak detector leak, lines
    static constexpr float kAccLoopLines    = 30.0f;   ///< control loop (pin 5), lines — the climb only
    static constexpr float kAccMaxGain      = 31.6f;   ///< [B] the > 30 dB range

    int   relative = 1;      ///< decoder switch against the Apple's: +1 / -1
    int   prevRelative = 1;
    float ident  = 0.0f;
    bool  colour = false;
    float saturation = 0.0f; ///< 0 killed .. 1 the user's setting
    float accPeak = 1.0f;    ///< the A.C.C.'s held burst level (full burst = 1)
    float accGain = 1.0f;    ///< chroma gain the A.C.C. applies

    /// Runs one scanline; returns the line's chroma.
    LineColour observe(const LineBurst& b);
};

/// The code for a line's numbers (LineChroma from LineColour).
LineChroma lineChromaOf(const LineColour& c);

/// The monitor's answer for the 192 visible lines of a frame.
/// `standard` picks the monitor (NTSC killer, PAL decoder). `detail`, when
/// given, receives the numbers (LineColour) — what a pipeline that scales
/// chroma, or runs the delay line itself (the OE demod's PAL mode), needs.
void monitorLineChroma(const ColourBurstFrame& frame, VideoStandard standard,
                       std::array<LineChroma, 192>& out,
                       std::array<LineColour, 192>* detail = nullptr);

} // namespace pom2

#endif // POM2_BURST_MONITOR_H
