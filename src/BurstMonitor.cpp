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
#include <array>
#include <cmath>
#include <vector>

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
    // PAL //e + TM-1010PN: a missing burst followed by a short one
    // leaves the picture coloured. Model rapid phase acquisition while
    // identification is still strong. Keep the actual falls, delay line
    // and ACC, and the slow recharge for sustained losses of lock.
    // [F] What that predicts for a run of N burst-less lines (falls 0, so
    // the two switches drift one step a line) between full bursts, worked
    // through on this code on 2026-12-16: N = 1 keeps its colour (the hold
    // resets the switch), every EVEN N keeps it too (the switches are back
    // in step), every ODD N from 3 on is an identification error — 8-10
    // lines of inverted colour, 12-14 lines under half gain in all — and
    // from N = 10 the colour begins to fade inside the run. The hold
    // re-arms on the run's fourth line, but by then `ident` (at most 0.42, a
    // full line's) has decayed under kIdentHigh and the forced reset cannot
    // fire: two lines is the whole window. Nothing photographed covers
    // N > 2; settled by photographs of runs of 1-8 burst-less lines
    // (docs/backlog/display.md).
    if (!b.mask && wasOn && ident > kIdentHigh && !holdLines)
        holdLines = 2;
    else if (holdLines) {
        if (b.mask == (1u << kBurstStates) - 1) {
            if (ident > kIdentHigh && !recharging) relative = 1;
            holdLines = 0;
        } else --holdLines;
    }
    static const float a = std::exp(-1.0f / kIdentLines);
    ident = ident * a + (1.0f - a) * b.ident * static_cast<float>(relative);
    // The identification (header): an error is found when the capacitor has
    // fallen below the Schmitt trigger's low level; it is then recharged, the
    // detector still pulling against it, and the flip-flop toggles when it
    // has come back above the high level — not before.
    if (recharging) ident += kRecharge;
    if (!recharging && ident < -kIdentLow) recharging = true;
    if (recharging && ident > kIdentHigh) {
        recharging = false;
        relative   = -relative;
    }
    if (!colour && ident > kOn)        colour = true;
    else if (colour && ident < kOff)   colour = false;
    // Cut (the killer, or a recharge: the flip-flop is wrong until it ends),
    // the colour does not vanish on the line: what is shown fades out over
    // kCutLines (header). Released, the saturation control climbs back and
    // chroma shows only above the control range's floor — from the bottom
    // when the fade had finished, which is every fitted case; from where the
    // fade stood when the cut was shorter than it.
    // [F] That last case: no photograph covers a cut shorter than the fade.
    //     It is the header's reading — one capacitor on the saturation
    //     control, discharging then charging — carried through: the control
    //     restarts at the level that shows what the fade still showed. The
    //     rule of the morning of 2026-12-05 restarted it from the bottom and
    //     let the fade run on underneath: grey for as many lines as the cut,
    //     a few lines later (found by a reviewer's probe the same day).
    //     Settled by: a photograph of a 2-state run of about ten lines in
    //     the middle of the picture.
    const bool on = colour && !recharging;
    if (on && !wasOn && fade > 0.0f)
        saturation = kSatThreshold + fade * (1.0f - kSatThreshold);
    wasOn = on;
    saturation = on ? std::min(1.0f, saturation + 1.0f / kSatRampLines) : 0.0f;
    const float rise = std::clamp((saturation - kSatThreshold) / (1.0f - kSatThreshold), 0.0f, 1.0f);
    fade = on ? rise : std::max(0.0f, fade - 1.0f / kCutLines);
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
    c.gain = fade;
    if (c.gain > 0.0f) c.gain *= accGain;
    c.v = 0.5f * static_cast<float>(relative + prevRelative);   // the delay line
    c.relative = static_cast<int8_t>(relative);
    prevRelative = relative;
    return c;
}

void PhilipsCm8802::prepare(const ColourBurstFrame& frame)
{
    int bursts = 0;
    for (int y = 0; y < frame.lineCount; ++y)
        if (frame.lines[static_cast<std::size_t>(y)].mask != 0) ++bursts;
    frameKilled = bursts < kMinBurstLines || ((frame.lineCount - bursts) & 1) != 0;
}

LineColour PhilipsCm8802::observe(const LineBurst& b)
{
    // The monitor's switch steps every line, the Apple's once per CLRGATE'
    // fall (POM2's own Apple side): an even count leaves them one apart.
    if ((b.falls & 1u) == 0) relative = -relative;
    if (b.mask == 0) {
        identLock = std::max(0, identLock - 1);          // nothing to look at
    } else {
        if (relative < 0) {
            ++identWrong;
            if (identLock == 0 || identWrong >= kIdentSlow) {
                relative   = 1;                          // the identification corrects it
                identWrong = 0;
            }
        } else {
            identWrong = std::max(0, identWrong - 1);
        }
        identLock = std::min(kIdentLock, identLock + 1);
        decoded   = relative;                            // burst-less lines keep this
    }
    LineColour c;
    c.gain     = frameKilled ? 0.0f : 1.0f;
    // LineColour::v is the factor AFTER the delay line, as PalDecoder's: the
    // line where the switch changes averages the two signs and cancels R-Y.
    c.v        = 0.5f * static_cast<float>(decoded + prevDecoded);
    c.relative = static_cast<int8_t>(decoded);
    prevDecoded = decoded;
    return c;
}

namespace {
// One line's untrapped luminance (the stripes: the dot stream through the
// monitor's response, minus the trapped luminance) demodulated against the
// 4.43 MHz reference at that line's phase, low-passed. `sw` is the R-Y
// reference's sign on this line.
void crossColourOfLine(const std::uint8_t* dots, int width, int line, float sw,
                       float* u, float* v)
{
    // `static`: the table's initialiser below is a capture-less lambda, and
    // MSVC (C3493) does not let one read a local constexpr float — GCC and
    // Clang do. A static needs no capture on any of the three.
    static constexpr int   kMax = 560;
    static constexpr float kTwoPi = 6.28318530718f;
    static constexpr float kCyclesPerDot  = 4.43361875f / 14.2505f;   // 0.311120
    static constexpr float kCyclesPerLine = kCyclesPerDot * 912.0f - 283.0f;   // frac(283.7416) = 0.7416
    const float kc = kTrapOutStripeContrast, ks = 0.5f * (1.0f - kc);
    float pu[kMax], pv[kMax];
    const int w = std::min(width, kMax);
    auto dot = [&](int x) { return (x >= 0 && x < w && dots[x]) ? 1.0f : 0.0f; };
    // The reference's phase is a dot's part plus a line's part: the dots'
    // sines are a table, the line's one pair — 1120 sin/cos a line cost
    // 6.6 ms a frame, on pipelines that paint under the state lock (bug hunt
    // 2026-12-04).
    struct DotPhase { std::array<float, kMax> s, c; };
    static const DotPhase tab = [] {
        DotPhase t{};
        for (int x = 0; x < kMax; ++x) {
            const float th = kTwoPi * kCyclesPerDot * static_cast<float>(x);
            t.s[static_cast<std::size_t>(x)] = std::sin(th);
            t.c[static_cast<std::size_t>(x)] = std::cos(th);
        }
        return t;
    }();
    const float line0 = kTwoPi * kCyclesPerLine * static_cast<float>(line);
    const float ls = std::sin(line0), lc = std::cos(line0);
    for (int x = 0; x < w; ++x) {
        const float a = dot(x - 1), b = dot(x), d = dot(x + 1);
        const float stripes = ks * (a + d) + kc * b
                            - (dot(x - 2) + 2.0f * (a + b + d) + dot(x + 2)) * 0.125f;
        const float xs = tab.s[static_cast<std::size_t>(x)], xc = tab.c[static_cast<std::size_t>(x)];
        pu[x] = 2.0f * stripes * (xs * lc + xc * ls);        // sin(dot + line)
        pv[x] = 2.0f * stripes * (xc * lc - xs * ls) * sw;   // cos(dot + line)
    }
    // The demodulator's low-pass: a 13-dot raised cosine, sum 1.
    static const std::array<float, 7> k = [] {
        std::array<float, 7> t{};
        float sum = 0.0f;
        for (int i = 0; i <= 6; ++i) {
            t[static_cast<std::size_t>(i)] = 0.5f * (1.0f + std::cos(3.14159265f * float(i) / 7.0f));
            sum += (i == 0 ? 1.0f : 2.0f) * t[static_cast<std::size_t>(i)];
        }
        for (auto& e : t) e /= sum;
        return t;
    }();
    for (int x = 0; x < w; ++x) {
        float su = 0.0f, sv = 0.0f;
        for (int i = -6; i <= 6; ++i) {
            const int xi = x + i;
            if (xi < 0 || xi >= w) continue;
            const float kk = k[static_cast<std::size_t>(i < 0 ? -i : i)];
            su += pu[xi] * kk;
            sv += pv[xi] * kk;
        }
        u[x] = su;
        v[x] = sv;
    }
}
} // namespace

void palCrossColour(const std::uint8_t* dots, const std::uint8_t* prev, int width, int line,
                    float* dU, float* dV, float amount, PalCrossColourCache* cache)
{
    constexpr int kMax = 560;
    const int w = std::clamp(width, 0, kMax);     // a negative width asks for nothing
    if (!(amount > 0.0f)) {                       // none asked for (or not a number)
        std::fill(dU, dU + w, 0.0f);
        std::fill(dV, dV + w, 0.0f);
        return;
    }
    float u1[kMax], v1[kMax], u0[kMax] = {}, v0[kMax] = {};
    const float sw = (line & 1) ? -1.0f : 1.0f;
    crossColourOfLine(dots, w, line, sw, u1, v1);
    // The delay line: this line and the one before, whose reference stood
    // 0.742 cycle earlier and whose R-Y sign was the other one. A previous
    // line that carried no pattern (its trap in, or blanking) adds nothing.
    if (prev) {
        if (cache && cache->line == line - 1 && cache->dots == prev && w <= 560) {
            std::copy(cache->u.begin(), cache->u.begin() + w, u0);
            std::copy(cache->v.begin(), cache->v.begin() + w, v0);
        } else {
            crossColourOfLine(prev, w, line - 1, -sw, u0, v0);
        }
    }
    if (cache && w <= 560) {
        std::copy(u1, u1 + w, cache->u.begin());
        std::copy(v1, v1 + w, cache->v.begin());
        cache->line = line;
        cache->dots = dots;
    }
    for (int x = 0; x < w; ++x) {
        dU[x] = amount * 0.5f * (u1[x] + u0[x]);
        dV[x] = amount * 0.5f * (v1[x] + v0[x]);   // each already carries its line's sign
    }
}

LineChroma lineChromaOf(const LineColour& c)
{
    if (c.gain <= 0.0f) return LineChroma::Killed;
    if (c.v < 0.0f)     return LineChroma::VInverted;
    if (c.v == 0.0f)    return LineChroma::VCancelled;
    if (c.gain < 1.0f)  return LineChroma::Reduced;
    return LineChroma::Normal;
}

namespace {
/// How many frames a state that does not settle is followed before the walk
/// is taken as having no period (it is then shown restarting every so many
/// frames). A bound of this program's, not a property of the monitor: well
/// above the longest walk found (7 frames; the 2026-12-05 hunts' fuzzes).
constexpr int kMaxWalkFrames = 64;

/// The same monitor state, to what a picture can show.
bool sameState(const PalDecoder& a, const PalDecoder& b)
{
    // (`approx`, not `near`: <windows.h> defines that word as a macro.)
    const auto approx = [](float x, float y) { return std::fabs(x - y) < 1.0e-3f; };
    return a.holdLines == b.holdLines && a.relative == b.relative && a.prevRelative == b.prevRelative &&
           a.recharging == b.recharging && a.colour == b.colour &&
           a.wasOn == b.wasOn &&
           approx(a.ident, b.ident) && approx(a.saturation, b.saturation) && approx(a.fade, b.fade) &&
           approx(a.accPeak, b.accPeak) && approx(a.accGain, b.accGain);
}
} // namespace

void monitorLineChroma(const ColourBurstFrame& frame, VideoStandard standard,
                       std::array<LineChroma, 192>& out,
                       std::array<LineColour, 192>* detail, PalMonitor palMonitor,
                       std::uint32_t frameIndex)
{
    const int lines = frame.lineCount;
    out.fill(LineChroma::Normal);
    if (detail) detail->fill(LineColour{});
    if (lines <= 0) return;
    if (frame.allFull) return;                       // steady state: colour on, in step
    if (frame.allNone) {
        out.fill(LineChroma::Killed);
        if (detail) detail->fill(LineColour{0.0f, 0.0f, 1});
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
                    c ? LineColour{} : LineColour{0.0f, 0.0f, 1};
        }
        return;
    }

    if (palMonitor == PalMonitor::PhilipsCm8802) {
        PhilipsCm8802 d;
        d.prepare(frame);
        for (int pass = 0; pass < 3; ++pass)
            for (int y = 0; y < lines; ++y) d.observe(frame.lines[static_cast<std::size_t>(y)]);
        for (int y = 0; y < 192 && y < lines; ++y) {
            const LineColour c = d.observe(frame.lines[static_cast<std::size_t>(y)]);
            out[static_cast<std::size_t>(y)] = lineChromaOf(c);
            if (detail) (*detail)[static_cast<std::size_t>(y)] = c;
        }
        return;
    }

    PalDecoder d;
    const auto wholeFrame = [&] {
        for (int y = 0; y < lines; ++y) d.observe(frame.lines[static_cast<std::size_t>(y)]);
    };
    for (int pass = 0; pass < 3; ++pass) wholeFrame();
    // Has the monitor settled on this frame? Nearly always: one more frame
    // leaves it where it was, and the answer is read on it (header). When it
    // has not — the burst pattern and the identification beat against each
    // other — the monitor's state walks from frame to frame and comes round
    // after some frames: the picture shown is then the one of THIS frame in
    // that round, so the pattern crawls as the model says it does, instead
    // of standing still on one instant of it (until 2026-12-05). The frame
    // index is the emulated one: a frame painted twice is the same bytes.
    // The round is looked for among the states themselves — the first state
    // that comes back, whichever it is — not by waiting for the state after
    // the third frame to return: a frame that only settles on the fourth or
    // fifth was taken for one that never does, and showed that early state
    // once every 64 frames (a reviewer's fuzz, 2026-12-05: 5 patterns in
    // 5 792).
    {
        const PalDecoder at3 = d;
        wholeFrame();
        if (sameState(d, at3)) {
            d = at3;                                     // settled: the common frame
        } else {
            std::vector<PalDecoder> seen;                // the state at the start of each frame
            seen.reserve(static_cast<std::size_t>(kMaxWalkFrames));
            seen.push_back(at3);
            std::size_t first = 0, period = 0;           // the round: seen[first .. first+period)
            while (period == 0 && seen.size() < static_cast<std::size_t>(kMaxWalkFrames)) {
                for (std::size_t i = 0; i < seen.size(); ++i)
                    if (sameState(d, seen[i])) { first = i; period = seen.size() - i; break; }
                if (period == 0) { seen.push_back(d); wholeFrame(); }
            }
            if (period == 0) { first = 0; period = seen.size(); }   // none found: the whole run
            d = seen[first + frameIndex % period];
        }
    }
    for (int y = 0; y < 192 && y < lines; ++y) {
        const LineColour c = d.observe(frame.lines[static_cast<std::size_t>(y)]);
        out[static_cast<std::size_t>(y)] = lineChromaOf(c);
        if (detail) (*detail)[static_cast<std::size_t>(y)] = c;
    }
}

} // namespace pom2
