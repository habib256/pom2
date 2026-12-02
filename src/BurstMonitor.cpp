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

// Monitor response to the per-line burst (BurstMonitor.h for the grades).

#include "BurstMonitor.h"

#include <algorithm>
#include <cmath>

namespace pom2 {

bool NtscColourKiller::observe(const LineBurst& b)
{
    // Gated burst states: window positions kGateFirst.. (hpos 15-16).
    const int gated = ((b.mask >> kGateFirst) & 1) + ((b.mask >> (kGateFirst + 1)) & 1);
    // GSSquared's burst_cycles is the GATED count: a burst that falls wholly
    // before the gate (hpos 13-14 only) decays like no burst at all.
    if (gated > 0) level = std::min(level + gated * kPerCycle, kMaxLevel);
    else           level = std::max(level - kDecay, 0);
    if (!colour && level > kOnLevel)       colour = true;
    else if (colour && level < kOffLevel)  colour = false;
    return colour;
}

LineColour PalDecoder::observe(const LineBurst& b)
{
    // The decoder's bistable steps every line, the Apple's once per CLRGATE'
    // fall: an even count leaves the two one step apart.
    if ((b.falls & 1u) == 0) relative = -relative;
    static const float a = std::exp(-1.0f / kIdentLines);
    ident = ident * a + (1.0f - a) * b.ident * static_cast<float>(relative);
    if (ident < -kFlip) {               // identification sets the bistable
        relative = -relative;
        ident    = -ident;
    }
    if (!colour && ident > kOn)        colour = true;
    else if (colour && ident < kOff)   colour = false;
    // The killer pulls the saturation control down at once; released, it
    // climbs back, and chroma shows only above the control range's floor.
    saturation = colour ? std::min(1.0f, saturation + 1.0f / kSatRampLines) : 0.0f;
    // The A.C.C. (header): the burst read over the key, a held peak that
    // leaks, a loop that follows it. Full bursts everywhere leave it at
    // exactly 1, so an untouched picture is unchanged.
    {
        int states = 0;
        for (unsigned m = b.mask & 0xFu; m; m &= m - 1u) ++states;
        static const float full = 1.0f - std::exp(-4.0f / kAccDetectStates);
        const float det = (1.0f - std::exp(-static_cast<float>(states) / kAccDetectStates)) / full;
        static const float leak = std::exp(-1.0f / kAccPeakLines);
        accPeak = std::max(states >= 4 ? 1.0f : det, accPeak * leak);
        const float target = accPeak > 1.0f / kAccMaxGain ? 1.0f / accPeak : kAccMaxGain;
        // A peak detector charges at once and leaks slowly: a full burst
        // brings the gain straight back down (exactly 1 when the peak is
        // full), only the climb goes through the loop.
        if (target < accGain) accGain = target;
        else                  accGain += (target - accGain) / kAccLoopLines;
        // Within half an 8-bit step of 1 is 1: a frame whose bursts leaked
        // a hair must not be re-scaled for nothing.
        if (std::fabs(accGain - 1.0f) < 1.0f / 512.0f) accGain = 1.0f;
    }
    LineColour c;
    c.gain = std::clamp((saturation - kSatThreshold) / (1.0f - kSatThreshold), 0.0f, 1.0f);
    if (c.gain > 0.0f) c.gain *= accGain;
    c.v = 0.5f * static_cast<float>(relative + prevRelative);   // the delay line
    c.relative = static_cast<int8_t>(c.gain > 0.0f ? relative : 0);
    prevRelative = relative;
    return c;
}

LineChroma lineChromaOf(const LineColour& c)
{
    if (c.gain <= 0.0f) return LineChroma::Killed;
    if (c.v < 0.0f)     return LineChroma::VInverted;
    if (c.v == 0.0f)    return LineChroma::VCancelled;
    if (c.gain < 1.0f)  return LineChroma::Reduced;
    return LineChroma::Normal;
}

void monitorLineChroma(const ColourBurstFrame& frame, VideoStandard standard,
                       std::array<LineChroma, 192>& out,
                       std::array<LineColour, 192>* detail)
{
    const int lines = frame.lineCount;
    out.fill(LineChroma::Normal);
    if (detail) detail->fill(LineColour{});
    if (lines <= 0) return;
    if (frame.allFull) return;                       // steady state: colour on, in step
    if (frame.allNone) {
        out.fill(LineChroma::Killed);
        if (detail) detail->fill(LineColour{0.0f, 0.0f, 0});
        return;
    }

    if (standard == VideoStandard::NTSC) {
        NtscColourKiller k;
        for (int pass = 0; pass < 3; ++pass)         // steady state (header)
            for (int y = 0; y < lines; ++y)
                k.observe(frame.lines[static_cast<std::size_t>(y)]);
        for (int y = 0; y < 192 && y < lines; ++y) {
            const bool c = k.observe(frame.lines[static_cast<std::size_t>(y)]);
            out[static_cast<std::size_t>(y)] = c ? LineChroma::Normal : LineChroma::Killed;
            if (detail)
                (*detail)[static_cast<std::size_t>(y)] =
                    c ? LineColour{} : LineColour{0.0f, 0.0f, 0};
        }
        return;
    }

    PalDecoder d;
    for (int pass = 0; pass < 3; ++pass)
        for (int y = 0; y < lines; ++y) d.observe(frame.lines[static_cast<std::size_t>(y)]);
    for (int y = 0; y < 192 && y < lines; ++y) {
        const LineColour c = d.observe(frame.lines[static_cast<std::size_t>(y)]);
        out[static_cast<std::size_t>(y)] = lineChromaOf(c);
        if (detail) (*detail)[static_cast<std::size_t>(y)] = c;
    }
}

} // namespace pom2
