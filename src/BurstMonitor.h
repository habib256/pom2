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
// assumed to have seen this frame's burst on the frames before. A re-render
// of one frame (60 Hz UI over 50 Hz PAL) stays byte-identical, and an effect
// a program repeats every frame is shown as the monitor has settled on it —
// except a pattern it does not settle on. The first found (a fuzz of 6 000
// frames, bug hunt 2026-12-04): TEXT on every third line with full bursts
// between — a grey picture with nine PAIRS of inverted lines (gain 0.28, then
// a fading 0.12 line; single lines before the fade of the cut) that move three
// lines a frame and come round after seven frames. There are more (bug hunt
// 2026-12-05): a burst-less line every fifth line with full bursts between
// walks with period 2 for most phases of the frame's wrap (a pair of inverted
// lines shown every other frame, 25 Hz); every sixth line with 3-state bursts
// between, period 3 (every visible line killed: only the state walks); every
// seventh, period 2 (visible); every eighth, period 5 (every line killed
// again). The list is not closed. Such a frame is shown as
// its own step of that walk, by the emulated frame's number: the lines crawl
// (they stood still on one instant until 2026-12-05). [F] What a real
// monitor does with that pattern is not known; this is the model's own
// answer, followed frame by frame. Settled by: a video capture of the JVC
// showing TEXT on every third line over full bursts. An odd number of burst-less lines
// settles on this monitor (the Philips model cuts such a frame whole). The transient of a mode change,
// a few frames on real iron, is not modelled. [F] settled by: a video
// capture of a real monitor across a TEXT -> graphics switch.

#ifndef POM2_BURST_MONITOR_H
#define POM2_BURST_MONITOR_H

#include "ColourBurst.h"
#include "CpuClock.h"

#include <array>
#include <cstddef>
#include <cstdint>

namespace pom2 {

/// What the monitor leaves of one visible line's chroma.
enum class LineChroma : uint8_t {
    Normal     = 0,   ///< colour as usual
    Killed     = 1,   ///< colour killer active: luminance only
    VInverted  = 2,   ///< PAL: the decoder's switch out of step, R-Y negated
    VCancelled = 3,   ///< PAL: the delay line averaged an in-step and an
                      ///< out-of-step line — R-Y cancels, B-Y stays
    Reduced    = 4,   ///< PAL: chroma partly there — coming back after the
                      ///< killer releases, or fading out after a cut
};

/// The same answer as numbers, for pipelines that scale chroma: `gain` the
/// chroma amplitude (0 killed, 1 full; above 1 where the PAL monitor's A.C.C.
/// raised it after weak bursts — the code stays Normal), `v` the R-Y factor after the PAL
/// delay line (+1, 0, -1), `relative` the switch's sign on this line alone,
/// before the delay line (+1 / -1, killed or not — the OE demod's own delay
/// line signs each line's R-Y with it before averaging).
struct LineColour {
    float  gain     = 1.0f;
    float  v        = 1.0f;
    int8_t relative = 1;
};

/// NTSC: the AppleColor Composite Monitor IIe killer. The monitor is the
/// platinum A2M6021 ("a IIe with AppleColor IIe monitor", GSSquared issue
/// #217), built by one vendor, series "H" ([B] Apple Service Technical
/// Procedures vol. 2, rev. Aug 88; [D] crtdatabase: Hitachi); its chroma IC
/// is not known — no schematic is public (looked for 2026-12-04). The
/// author's own known gap: full-line graphics after text turn colour on at
/// line 7 on the hardware, line 13 here.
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

/// THE MONITOR'S ACTUAL DECODER (found 2026-12-04; it is not a TDA3560).
/// [B] JVC service manual No. 51180 (Jan. 1997), TM-1010PN, schematic p. 12
///     and parts list, read on the page image (archive.org item
///     manual_TM1010PN_JVC): the chroma IC is IC303, a Panasonic **AN5625N**
///     ("CHROMA PROCESSING"), with DL302 the 1H delay line and X301 the
///     4.43 MHz crystal. Around it: pin 13 "colour killer filter" (9.5 V) —
///     C325 0.015 uF and R357 680 kOhm to ground, 10.2 ms = 159 lines; pin 12
///     "APC filter" (7.8 V) — C323 0.01 uF, and C324 10 uF in series with
///     R350 22 kOhm; pin 10 "ACC filter" (8.8 V) — C320 0.47 uF with R347
///     220 kOhm (103 ms; topology not fully traced); pin 14 the burst gate
///     pulse. The drawing's blocks: BURST GATE -> COLOR KILLER -> LINE IDENT.
/// [B] Panasonic "ICs for TV", AN5625N, pp. 292-294 (page images): block
///     diagram ACC Det. / Burst Gate / Color Killer Det. (pin 13) / APC Det.
///     / Line Ident. / Static Flip-flop / 1H Flip-flop (pin 2, H pulse); "PAL
///     color killer level" 38 / 43 / 48 dB below a 150 mV p-p colour bar; APC
///     pull-in +-500 Hz min. No ident pin: the identification is internal
///     and the killer's filter is the only external time constant on that
///     path. The data sheet has NO text on how the killer decides, on its
///     delays, on how the identification sets the flip-flop, or on short
///     bursts.
/// What that changes here: the STRUCTURE below stands (a detector on one
/// capacitor, a killer, a flip-flop the identification corrects, a delay
/// line, an A.C.C.) and so do the fitted numbers, which are measurements of
/// this monitor; the Philips quotations are an ANALOGY from another maker's
/// IC, good for what a PAL decoder of that generation does, not evidence for
/// this one. Two things do not carry over as written: this IC has no 330 nF
/// ident capacitor and no sandcastle (its burst gate is a pulse on pin 14);
/// and the passive constants above (159 lines on the killer, ~1600 on the
/// A.C.C.) are 15-32 times the fitted ones (4.9 lines, 110 lines) — the IC's
/// own charge and discharge currents set the real rates, and they are not
/// published. A leaky integrator at 159 lines with a clamp was worked
/// through by hand against the measured transitions on 2026-12-04: for the
/// killer to act 16 lines after full bursts stop, every threshold has to sit
/// within 10 % under the clamp (the bleed is all that moves the capacitor
/// under 2-state bursts); the correction and the release then follow each
/// other within a line or two, and colour comes back after inverted lines
/// exactly as fast as after killed ones — the photographs show it 8 lines
/// later. (A random search of that model, 36 000 sets, found none that even
/// holds the steady states: the region is that narrow.) So the passive RC
/// alone does not explain the monitor either; what does is the maker's own
/// identification circuit, from its patents (the constants' block below).
/// [F] Settled by: the AN5625N's internal schematic (a Matsushita patent or
///     a chassis training manual), or a scope on pin 13 across a transition.
///
/// PAL: a decoder of the TDA3560's generation, described by ANALOGY with it
/// ([B] for that IC, not for the monitor's: Philips data book 1986, TDA3560 pins 2,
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
/// `relative` into a one-pole integrator — the voltage on the killer's
/// capacitor. Below -kIdentLow an identification error is found: the
/// capacitor is recharged (kRecharge a line, the detector still pulling
/// against it) and the flip-flop toggles when it is back above kIdentHigh
/// (the constants' block below, with its sources). The killer acts below
/// kOff and releases above kOn; the colour is also muted while a recharge
/// runs. Cut, the colour fades out over kCutLines; releasing lets the
/// saturation voltage climb back — from the bottom when the fade had
/// finished, from where it stood otherwise — over
/// kSatRampLines, chroma only showing above kSatThreshold of the way (the
/// floor of the control range): colour returns several lines after the
/// burst. The picture's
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
///       suffice is a further report, not a photograph [F]; the model
///       leaves a trace on the first visible line with a 15-line lead of
///       2-state bursts, gain 0.08, and none with 16 — the PalDecoder
///       block below);
///     - 1-state bursts: grey down to visible line 8, the negated colour
///       rises over lines 9-12 and stays to the bottom — killed by line 16,
///       colour back at ~25, full at ~28.
///     History of the fit. 2026-11-28: integrator 9 lines, thresholds 0.02 /
///     0.03, saturation ramp 12 with a 0.75 floor (36 lines to kill: the top
///     20 lines of such a picture stayed in colour). 2026-12-02: 6 lines,
///     flip 0.06, on 0.05, off 0.04, ramp 10, floor 0.70 — the kill right,
///     normal colour back 4.5-5.6 lines early after 1-state lines, the
///     negated colour ending at once. 2026-12-04: no single-pole detector
///     does better (ten variants; the kill must be fast from a weak drive and
///     the release slow from a strong one), and the mechanism was the
///     missing piece — the Schmitt trigger and recharge of the constants'
///     block below, which held three of the four transitions; the fourth
///     (the negated colour's three lines) came on 2026-12-05 with the fade
///     of the cut, kCutLines. DEV § Colour burst per scanline.
/// [F] The values themselves are the IC's internal currents and external
///     RCs. The external ones are known since 2026-12-04 (the block above);
///     the internal currents are not. AccurApple's whole-frame killer
///     (gfx_tv3.rs @ 15ed7739, fitted to a Philips CM8802) is a different
///     monitor: this one's killer is per line. AppleWin @ 0aee064a (colour
///     off at once on 50 Hz) likewise.
/// Which PAL monitor answers the burst. The Apple's side is the same for all
/// (ColourBurst.h); hues and saturation are too — nothing measured tells two
/// monitors apart there. What differs is the killer and the identification.
enum class PalMonitor : std::uint8_t {
    /// JVC TM-1010PN, a Panasonic AN5625N: PalDecoder below. [A] the one
    /// monitor photographed for POM2; the default.
    JvcTm1010pn = 0,
    /// Philips CM8802, a TDA4510: PhilipsCm8802 below — another emulator
    /// author's model of his own monitor, restated. [D].
    PhilipsCm8802 = 1,
};
inline constexpr int kPalMonitorCount = 2;

/// A PalMonitor's spelling as a host writes it — the desktop's `pal_monitor`
/// setting, the libretro core option, pom2_headless's --pal-monitor, the
/// corpus manifest's `pal-monitor`. One table for all of them; NUL-terminated
/// compares, so this header takes no <string>.
inline constexpr const char* palMonitorKey(PalMonitor m)
{
    return m == PalMonitor::PhilipsCm8802 ? "philips_cm8802" : "jvc_tm1010pn";
}
/// Strict, for a name a user typed: true, with `out` set, only for a spelling
/// palMonitorKey gives.
inline bool parsePalMonitorKey(const char* key, PalMonitor& out)
{
    for (int i = 0; key && i < kPalMonitorCount; ++i) {
        const auto m = static_cast<PalMonitor>(i);
        const char* a = key;
        const char* b = palMonitorKey(m);
        while (*a != '\0' && *a == *b) { ++a; ++b; }
        if (*a == *b) { out = m; return true; }
    }
    return false;
}
/// Lenient, for a stored setting: an unknown or absent name is the JVC, the
/// default.
inline PalMonitor palMonitorFromKey(const char* key)
{
    PalMonitor m = PalMonitor::JvcTm1010pn;
    return parsePalMonitorKey(key, m) ? m : PalMonitor::JvcTm1010pn;
}

struct PalDecoderTuning;   // below PalDecoder: its defaults are PalDecoder's constants

struct PalDecoder {
    /// THE IDENTIFICATION, SINCE 2026-12-04: a Schmitt trigger and an active
    /// recharge, not a mirror.
    /// [B, by analogy — a Matsushita patent, not a document that names the
    ///     AN5625N] JP H06-083456 B2 (Matsushita, 1987, "line identification
    ///     circuit"), the conventional circuit it starts from (its Fig. 2;
    ///     read as the Japanese text's OCR with a machine translation, the
    ///     drawing not seen): the synchronous detection is held as a voltage
    ///     on one capacitor; a killer comparator reads it; a Schmitt trigger
    ///     reads it too, and on an identification error — the voltage having
    ///     fallen — a transistor switches on and CHARGES the capacitor until
    ///     the comparator reverts, and only then is the pulse produced that
    ///     toggles the flip-flop. US 4,300,155 (Matsushita, priority 1979;
    ///     page images read), whose two flip-flops are the AN5625N's "1H
    ///     Flip-flop" and "Static Flip-flop": the static one is reversed
    ///     "exactly once when detecting a mistaken demodulating polarity",
    ///     and one filtered node carries the killer's level and the
    ///     identification's.
    ///     So the correction comes at the END of a recharge, with the
    ///     capacitor high — where this model used to correct at the low
    ///     crossing and mirror the stored value. During the recharge the
    ///     flip-flop is still wrong and the detector still pulls down: that
    ///     is the long grey after inverted lines, which no single-pole
    ///     detector gave (ten variants tried the same day, DEV).
    /// The colour is MUTED during the recharge: the flip-flop is known wrong
    /// until it ends. Without that the killer, which releases at kOn, let
    /// the still-inverted colour back for about eight lines before the
    /// toggle at kIdentHigh — a second band of inverted colour that no
    /// photograph shows (bug hunt 2026-12-04; the first fit of that day
    /// measured only the half-rise of each colour and did not see it).
    /// [F] that the IC mutes: no document says so; the photographs do (grey,
    ///     not inverted colour, between the two).
    /// [A] the same photographs as above, the four transitions in one count
    ///     (lines after the run's last line, at half rise or half fall; the
    ///     model's figures without the A.C.C., which brings the first 0.1
    ///     line earlier):
    ///
    ///         transition                         photographs   model   before
    ///         1-state colour appears (line)      10.2          10.4    8.5
    ///         colour back after 2-state lines     7.5           7.4    8.5
    ///         negated colour ends after a run     2.7-4.2       3.2    0.5
    ///         normal colour back after it        14.9-16.1     15.4   10.5
    ///
    ///     with the killer acting by the first visible line 16 lines after
    ///     full bursts stop, and a trace of colour left on that line with a
    ///     15-line lead of 2-state bursts (gain 0.077 from the decoder, 0.079
    ///     with the A.C.C.) — the report that 15 does not suffice. With
    ///     burst-less lines instead, a 15-line lead leaves no trace (14 does).
    ///     THE CUT IS A FADE (2026-12-05): cut by the killer or by a
    ///     recharge, the colour goes down over kCutLines instead of on the
    ///     line — the third transition, which ended at once (0.5) until
    ///     then. It is a quantity of its own: in every fitted case the fade
    ///     has finished when the colour returns, and the saturation voltage
    ///     restarts from the bottom, so the three returns are untouched (the
    ///     same figures to the hundredth), and the four TRANSITIONS hold when
    ///     any one of the nine constants moves by 5 % (each by a line at
    ///     most). The 16-line kill does NOT: kIdentLines x1.04 already leaves
    ///     gain 0.08 on the first visible line with a 16-line lead (the other
    ///     eight at +-5 % keep it). The killer itself acts about ten lines
    ///     after the full bursts stop and the fade spends the margin it had,
    ///     so by construction the kill sits on the edge the 15/16-line report
    ///     describes. Making the saturation voltage itself fall
    ///     slowly had met the figure only on a knife's edge (2026-12-04: the
    ///     voltage then was not at the bottom when a short recharge ended,
    ///     and the returns moved by whole lines), and so had letting the
    ///     A.C.C. gain reach the identification (2026-12-05, tried and left).
    /// [F] kCutLines is fitted to that one figure and to the 15/16-line
    ///     report; what in the IC makes it — the saturation control's
    ///     capacitor discharging is the likely reading — no document says.
    ///     Settled by: a scope on pin 13, or on the saturation control's
    ///     capacitor, across a cut.
    /// [F] All nine values are fitted. Settled by: a scope on pin 13.
    static constexpr float kIdentLines     = 4.9f;    ///< detector time constant, lines
    static constexpr float kIdentLow       = 0.074f;  ///< Schmitt: error found below -kIdentLow
    static constexpr float kIdentHigh      = 0.20f;   ///< Schmitt: recharge ends above; flip-flop toggles
    static constexpr float kRecharge       = 0.135f;  ///< recharge, per line
    static constexpr float kOn             = 0.064f;  ///< killer releases above
    static constexpr float kOff            = 0.060f;  ///< killer acts below
    static constexpr float kSatRampLines   = 8.4f;    ///< saturation recovery, lines
    static constexpr float kSatThreshold   = 0.77f;   ///< chroma starts this far up
    static constexpr float kCutLines       = 6.5f;    ///< colour fades out over, lines

    /// The A.C.C. (added 2026-12-02; independent of the constants above).
    /// [B, by analogy — another maker's IC; the monitor's AN5625N has an "ACC
    ///     Det." block and an ACC filter on pin 10, with no description]
    ///     TDA3560 (Philips data book 1986) pin 5: "The A.C.C. is obtained by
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
    ///     Settled by: a scope on the AN5625N's pin 10 (ACC filter), or a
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
    bool  recharging = false;   ///< identification error found, capacitor being recharged
    bool  colour = false;
    float saturation = 0.0f; ///< 0 killed .. 1 the user's setting
    float fade = 0.0f;       ///< the chroma still shown while the colour is cut
    // A locked receiver can recover phase on the next strong reference
    // after a brief dropout. The exact hold time remains an estimate.
    int   holdLines = 0;
    bool  wasOn = false;     ///< colour was shown on the line before (a release is seen)
    float accPeak = 1.0f;    ///< the A.C.C.'s held burst level (full burst = 1)
    float accGain = 1.0f;    ///< chroma gain the A.C.C. applies
    /// The nine fitted constants above, varied — nullptr (always, in the
    /// renderer) runs the constants themselves. For a host tool that asks
    /// what another value would predict (BurstPredict.h); not machine state.
    const PalDecoderTuning* tuning = nullptr;

    /// Runs one scanline; returns the line's chroma.
    LineColour observe(const LineBurst& b);
};

/// PalDecoder's nine fitted constants as values, for a tool that varies them
/// (pom2_burst_predict --tune / --fit, BurstPredict.h). The defaults ARE the
/// constants: a default tuning predicts what nullptr does, to the bit. The
/// grades are PalDecoder's ([F], fitted to the [A] photographs above).
struct PalDecoderTuning {
    float identLines   = PalDecoder::kIdentLines;
    float identLow     = PalDecoder::kIdentLow;
    float identHigh    = PalDecoder::kIdentHigh;
    float recharge     = PalDecoder::kRecharge;
    float on           = PalDecoder::kOn;
    float off          = PalDecoder::kOff;
    float satRampLines = PalDecoder::kSatRampLines;
    float satThreshold = PalDecoder::kSatThreshold;
    float cutLines     = PalDecoder::kCutLines;
};

/// What a PAL monitor's luminance keeps of the Apple's 3.56 MHz dot pattern
/// on a line whose trap is out (ColourBurst.h LineBurst::trap): the contrast
/// of the stripes, 1 = the dot stream itself. One number for every pipeline,
/// on a line that keeps its colour and on a killed one alike:
/// the OE demod's wide luminance kernel is {k, 1-2k, k} with 1-2k this value
/// at fs/4, and the LUT/MAME and AppleWin pipelines add the same stripes to
/// the colour they paint (Apple2Display_Burst.cpp).
/// [A] Real PAL //e + JVC TM-1010PN, photographs of 2026-12-04 (five-bar test
///     picture, private; full bursts, then 3-state bursts whose TEXT period
///     covers the sync; read on the bars' reflection in the bezel, the tube
///     being over-exposed): with the trap out the bars are 16-29 % brighter in
///     the camera's values, white unchanged. Through a tube gamma of 2.2-2.5
///     that is a contrast of 0.44-0.74; 0.6 is its middle (0.5, a 1-2-1
///     binomial, until 2026-12-04). Check: stripes at 0.8 / 0.2 on a gamma-2.2
///     screen average 1.47 times the light of a flat 0.5, i.e. x1.19 in
///     encoded values.
/// [F] One frequency, one monitor, an assumed gamma — not a response curve.
///     Settled by: a capture of the monitor's response to a 3.56 MHz pattern.
inline constexpr float kTrapOutStripeContrast = 0.6f;

struct PhilipsTuning;   // below PhilipsCm8802: its defaults are its constants

/// PAL: the Philips CM8802, as the author of AccurApple modelled his own.
/// [D] AccurApple @ 15ed7739 (gitlab.com/wiz21/accurapple, AGPL-3.0),
///     src/gfx_tv3.rs:75-336 — the rules below are that file's, restated
///     from its description (no code taken). Its author: "this was modelled
///     after a Philips CM8802 monitor ... It has a TDA4510 IC to decode PAL
///     ... what you read hereafter is almost pure guess based on tests";
///     "This is a model of what I observe on my CRT, not of a known
///     circuit."
///     - A line "has a burst" when at least one of its four states does: a
///       shortened burst counts as a full one.
///     - The killer looks at one frame of lines: colour is cut when fewer
///       than 50 of them have a burst ("32 lines are not enough ... but 76
///       are. We take something in between") or when the number without a
///       burst is ODD — the two V switches then stand differently on each
///       frame. In a steady state that is one answer for the whole frame.
///     - The monitor's V switch toggles every line. On a line with a burst
///       where it disagrees with the Apple's, a counter goes up (down, to 0,
///       where they agree); the identification corrects the switch at once
///       when its filter is empty, and otherwise only when the counter
///       reaches 48. The filter gains 1 per burst line, to 8, and loses 1
///       per line without. So one burst-less line among full ones leaves V
///       inverted for 47 lines (the 48th wrong line is the one corrected);
///       a long run without burst is put right on
///       the first burst. His real-CRT check: "bands of graphics separated
///       by 2, 1 and 1 lines of text show up blue, blue, mauve, blue".
///     - Lines without a burst are decoded as the last line with one.
/// [B] Philips TDA4510 product specification (March 1986, text layer) p. 4:
///     "The colour-on delay, two or three field periods after
///     identification of the PAL signal, is achieved by a counter. The
///     colour is switched off immediately or at the latest one field period
///     after disappearance of the identification voltage" — a killer that
///     counts FIELDS, which is the whole-frame answer above. The IC is read
///     in the CM8833's service manual (IC501, TDA4510V2; the identification
///     / killer filter on pin 14 is 100 nF where the data sheet draws
///     22 nF); that the CM8802 shares that chassis is INFERRED from their
///     common user guide — no CM8802 schematic was found.
/// THE MECHANISM, AS FAR AS THE DOCUMENTS GO (research of 2026-12-04; not
/// what this struct runs — it runs the author's empirical rules above):
/// [B] TDA4510 data sheet, block diagram (page image): a "gated ident.
///     demodulator" keyed by the burst gate, an "H/2 switch", then pin 14;
///     the PAL flip-flop is clocked by every line and receives "ident".
/// [B] Signetics AN1551 (Feb 1987, the pin-compatible TDA4555; OCR): "the
///     H/2 demodulator ... line-sequentially reverses the signal polarity.
///     The pulses are then integrated by external capacitors ... an internal
///     biasing at half the supply voltage (6V) and a contribution from the
///     identification signal".
/// [B] US 4,414,563 (U.S. Philips, priority 1980; page images): "the colour
///     killer 3 is immediately switched off without any delay ... The
///     delayed switch-on ... is always performed during a vertical retrace."
///     So: one capacitor integrates each line's burst against the flip-flop
///     (6.0 V at rest, colour-on above 6.6 V, flip-flop corrected below
///     5.5 V), colour goes off at once and comes back only at a vertical
///     pulse, two or three fields later — a monitor that answers for the
///     frame. The author's rules agree with it in kind: "too few burst
///     lines" is the integrator under its threshold, "an odd number without
///     burst" is an identification that changes sign every frame and never
///     satisfies the field counter, the 48-line catch-up is the capacitor
///     falling to the correction level.
/// [D] What was MEASURED on his monitor, as his test scripts mark it
///     (composite/tests/tests_color_killer.lua, gfx_tv3.rs): a frame with 77
///     burst lines and an odd number without — black and white; 76 burst
///     lines with gaps of 2, 1 and 1 — colour, "blue, blue, purple, blue";
///     32 burst lines — black and white; a largest band under 25 lines —
///     always killed; bands moved by a key — "black and white during 2 or 3
///     frames then they stabilize as coloured" (the data sheet's delay); and
///     photographs of Crazy Cycles (black and white with TEXT through the
///     blanking, colour otherwise). One case is marked "should be", not
///     measured: 76 burst lines in single-line gaps, colour with alternate
///     bands — a leaky integrator would kill it (net about 4 lines).
/// [F] Not known: the integrator's currents and bias resistance (none
///     published), when exactly the correction acts, and whether a
///     shortened burst counts in proportion (it should, the demodulator
///     being keyed over the whole gate: an inference). That the CM8802 holds
///     a TDA4510 rests on the author's word; its own service manual was not
///     found (the "8802-8833" file in circulation is the CM8833's, and the
///     user guide shows the two are not the same board).
///     Settled by: on a real CM8802, that unmeasured case, and two 40-line
///     bands of opposite phase (the integrator predicts black and white,
///     these rules predict colour).
///
/// What is NOT taken from it: the Apple's side stays POM2's ([B] Sather:
///     the V switch steps on each CLRGATE' fall); the 40.5-degree rotation
///     AccurApple gives a coloured line that has no burst (its author: "I
///     don't know the exact mechanism") is not applied — POM2's pipelines
///     carry a chroma gain and an R-Y sign per line, not a hue; no A.C.C.
/// [F] How this monitor answers shortened bursts is this
///     model's consequence, not a measurement: 1- and 2-state bursts on
///     every line give NORMAL colour here (they "have a burst"), where the
///     JVC inverts and kills. Settled by: photographs of the five-bar
///     picture on a CM8802.
struct PhilipsCm8802 {
    static constexpr int kMinBurstLines = 50;   ///< fewer in a frame: colour cut
    static constexpr int kIdentLock     = 8;    ///< filter full after this many burst lines
    static constexpr int kIdentSlow     = 48;   ///< wrong lines before a filtered correction

    bool frameKilled = false;   ///< the frame's answer (prepare)
    int  relative    = 1;       ///< monitor's V switch against the Apple's
    int  decoded     = 1;       ///< as decoded: the last burst line's relative
    int  prevDecoded = 1;       ///< the line before's, for the delay line
    int  identLock   = 0;
    int  identWrong  = 0;
    /// The three constants above, varied (PhilipsTuning); nullptr runs the
    /// constants themselves — always, in the renderer.
    const PhilipsTuning* tuning = nullptr;

    /// The frame's killer answer, from all its lines.
    void prepare(const ColourBurstFrame& frame);
    /// Runs one scanline; returns the line's chroma.
    LineColour observe(const LineBurst& b);
};

/// PhilipsCm8802's three constants as values, for a tool that varies them
/// (BurstPredict.h). The defaults are the constants ([D] grades above).
struct PhilipsTuning {
    int minBurstLines = PhilipsCm8802::kMinBurstLines;
    int identLock     = PhilipsCm8802::kIdentLock;
    int identSlow     = PhilipsCm8802::kIdentSlow;
};

/// PAL cross-colour: what the monitor's chroma demodulator makes of the dot
/// pattern left in the luminance of a line whose trap is out — the fine
/// coloured texture of such lines. No constant of the picture is involved:
/// the pattern is at 3.56 MHz, the decoder's reference at 4.43, and the
/// difference is demodulated like any chroma.
/// [B] Sather, Understanding the Apple IIe, Table 3.1 p. 3-5 (PAL notes): a
///     14.2505 MHz dot clock, "912 14M periods in a horizontal scan" — the
///     reference turns 4.43361875 / 14.2505 = 0.311120 cycle a dot and
///     283.742 cycles a line (0.311120 x 912), so the beat (0.871 MHz)
///     starts 0.742 cycle further on each line.
/// [B] PAL: the decoder averages each line with the one before, the R-Y
///     reference reversed on alternate lines — which keeps |cos(pi x 0.742)|
///     = 0.69 of the beat in B-Y and |sin| = 0.73 in R-Y.
/// [A] Real PAL //e + JVC TM-1010PN, photographs: the texture is on exactly
///     the lines whose sync saw text, in the colours where the killer does
///     not act, and has no mean over a bar (DEV § PAL colour encoder).
/// [F] kCrossColourGain — how much of a 3.56 MHz component the decoder's
///     chroma band-pass lets through, 0.87 MHz off its centre — and the
///     demodulator's low-pass (a 13-dot raised cosine, about 0.61 at the
///     beat): neither is measured; the photographs show the texture, not its
///     amplitude. The frame's starting phase is fixed: the Apple's carrier is
///     not locked to its lines, so on the iron the texture crawls from frame
///     to frame, and a still picture is one instant of it. Settled by: a
///     well-exposed close-up of such a bar, and a video for the crawl.
inline constexpr float kCrossColourGain = 0.5f;

/// Cross-colour of one line. `dots` is the line's 560-dot stream (non-zero =
/// lit); `prev` the previous line's IF its luminance carried the pattern too
/// (its trap out), else nullptr — the delay line then averages with nothing;
/// `line` the scanline index.
/// Writes the B-Y and R-Y to ADD, in units of white = 1, before the line's
/// chroma gain (a killed line shows none). `amount` is the band-pass figure
/// above — the user's CRT setting, kCrossColourGain by default, 0 for none.
/// `cache`, when given, carries one line's demodulation to the next call: a
/// frame's lines asked in order then cost one demodulation each instead of
/// two (the previous line's was the line before's own work).
struct PalCrossColourCache {
    std::array<float, 560> u{}, v{};
    int line = -1000000;          ///< the line `u`/`v` belong to
    const std::uint8_t* dots = nullptr;   ///< and the row they were made from
};
void palCrossColour(const std::uint8_t* dots, const std::uint8_t* prev, int width, int line,
                    float* dU, float* dV, float amount = kCrossColourGain,
                    PalCrossColourCache* cache = nullptr);

/// The code for a line's numbers (LineChroma from LineColour).
LineChroma lineChromaOf(const LineColour& c);

/// The monitor's answer for the 192 visible lines of a frame.
/// `standard` picks the monitor (NTSC killer, PAL decoder). `detail`, when
/// given, receives the numbers (LineColour) — what a pipeline that scales
/// chroma, or runs the delay line itself (the OE demod's PAL mode), needs.
/// `palMonitor` picks the PAL monitor (ignored on NTSC).
/// `frameIndex` is the emulated frame's number: it matters only for a burst
/// pattern the JVC model does not settle on (the file's header), which is
/// shown as that frame's step of the monitor's walk.
/// `palTuning` / `philipsTuning` vary the PAL monitors' fitted constants
/// (BurstPredict.h's tool only; nullptr, the renderer's, runs the constants).
void monitorLineChroma(const ColourBurstFrame& frame, VideoStandard standard,
                       std::array<LineChroma, 192>& out,
                       std::array<LineColour, 192>* detail = nullptr,
                       PalMonitor palMonitor = PalMonitor::JvcTm1010pn,
                       std::uint32_t frameIndex = 0,
                       const PalDecoderTuning* palTuning = nullptr,
                       const PhilipsTuning* philipsTuning = nullptr);

// ── What the renderer decided, for inspectors ───────────────────────────
// The Beam Inspector shows each line's burst and the monitor's answer. It
// reads what the renderer itself computed for the last picture
// (Apple2Display::burstReport, filled by computeBurstResponse with the
// renderer's own inputs), never a second computation: the tool and the
// picture cannot disagree. The functions below only read a report.

/// Why there is, or is not, a burst to show.
enum class BurstReportKind : std::uint8_t {
    None        = 0,   ///< no Apple picture rendered yet
    CardPicture = 1,   ///< a card's own picture replaced the Apple's
    Monochrome  = 2,   ///< a monochrome display mode: no colour decoding
    RgbCard     = 3,   ///< an RGB card's picture: no composite wire
    Computed    = 4,   ///< `burst`, `colour`, `chroma` are the renderer's
};

struct BurstReport {
    BurstReportKind kind = BurstReportKind::None;
    /// The PAL //e's circuit (TCA650 encoder): a PAL burst, a PAL decoder
    /// answers. False on NTSC machines and on a //c or ][ on PAL timing,
    /// whose NTSC-style signal the NTSC rules decode.
    bool          palCircuit = false;
    PalMonitor    palMonitor = PalMonitor::JvcTm1010pn;
    BurstRules    rules{};
    std::uint32_t frameIndex = 0;
    /// The common frame (no TEXT or MIXED edge, TEXT off): every line full,
    /// every visible line in colour, and `burst.lines` left as it was — the
    /// renderer returns before computing it (line() answers instead).
    bool             uniformFull = false;
    ColourBurstFrame burst;                     ///< every scanline, VBL included
    std::array<LineColour, 192> colour{};       ///< the monitor, visible lines
    std::array<LineChroma, 192> chroma{};

    bool computed() const { return kind == BurstReportKind::Computed; }
    int  lineCount() const { return burst.lineCount; }
    /// Line `y` of the frame (0-191 visible, then VBL).
    LineBurst line(int y) const
    {
        if (uniformFull || y < 0 || y >= burst.lineCount) return LineBurst{0x0F, 1, 0.0f, true};
        return burst.lines[static_cast<std::size_t>(y)];
    }
};

/// The frame at a glance. Runs of burst-less lines are taken CIRCULARLY:
/// the monitor model runs the frame repeated (steady state, above), so a run
/// that ends at line 0 started in the previous frame's vertical blanking.
struct BurstFrameSummary {
    int lines = 0;                       ///< scanlines in the frame (262 / 312)
    int noBurst = 0, noBurstVbl = 0;     ///< lines with no burst state; of them in VBL
    int partial = 0, partialVbl = 0;     ///< lines with 1-3 states; of them in VBL
    int runs = 0, oddRuns = 0, evenRuns = 0, longestRun = 0;
    /// The first runs met from line 0 on, by start line and length (a start
    /// at 192 or later is in VBL; a run holding line 0 starts at its first
    /// line, in VBL, before 0).
    static constexpr int kListed = 3;
    int runStart[kListed] = {-1, -1, -1};
    int runLength[kListed] = {0, 0, 0};
    int lost = -1;                       ///< first visible line not in normal colour
    LineChroma lostAs = LineChroma::Normal;
    int back = -1;                       ///< first visible line after it in colour again
    int notNormal = 0;                   ///< visible lines not in normal colour
};
BurstFrameSummary summariseBurst(const BurstReport& r);

/// The first visible line at or after `y` the monitor shows in normal
/// colour; -1 when none is within the picture.
int burstColourBackAt(const BurstReport& r, int y);

/// The monitor that answers, as the inspector names it.
const char* burstMonitorName(const BurstReport& r);

/// Text for the inspector, into `out` (NUL-terminated, cut at `size`):
///   describeBurstLine:    "Burst   full (H13-16)" / "none: TEXT at H13-16" /
///                         "2 of 4 (H15-16)", and on PAL the phase step and
///                         whether the decoder is in step;
///   describeMonitorLine:  "Monitor <name>: grey (colour killer), colour back
///                         at line 66";
///   describeBurstFrame:   the summary in one line.
/// A report that is not `computed()` gives the reason instead.
void describeBurstLine(const BurstReport& r, int y, char* out, std::size_t size);
void describeMonitorLine(const BurstReport& r, int y, char* out, std::size_t size);
void describeBurstFrame(const BurstReport& r, char* out, std::size_t size);

} // namespace pom2

#endif // POM2_BURST_MONITOR_H
