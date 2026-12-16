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

// The quick test's predicted answers (BurstPredict.h).

#include "BurstPredict.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace pom2::calib {

namespace {

constexpr int kPalLines  = 312;
constexpr int kNtscLines = 262;
constexpr int kVblLine   = 192;   // the disk's base state is thrown here every frame

std::uint64_t at(int line, int hpos)
{
    return static_cast<std::uint64_t>(line) * 65u + static_cast<std::uint64_t>(hpos);
}

const PalDecoderTuning* palOf(const Tuning* t) { return t ? &t->pal : nullptr; }
const PhilipsTuning* philipsOf(const Tuning* t) { return t ? &t->philips : nullptr; }

bool normalLine(const LineColour& c) { return c.gain >= 0.5f && c.v >= 0.5f; }
bool invertedLine(const LineColour& c) { return c.gain >= 0.5f && c.v <= -0.5f; }

int answerOf(const BandScreen& s, const ColourBurstFrame& f, Model m, const Tuning* t,
             int* invertedLines)
{
    if (invertedLines) *invertedLines = 0;
    const bool ntsc = m == Model::Ntsc;
    std::array<LineChroma, 192> out{};
    std::array<LineColour, 192> d{};
    monitorLineChroma(f, ntsc ? VideoStandard::NTSC : VideoStandard::PAL, out, &d,
                      m == Model::Philips ? PalMonitor::PhilipsCm8802 : PalMonitor::JvcTm1010pn, 0,
                      palOf(t), philipsOf(t));
    const int bandFirst = s.bottom - s.n;
    if (s.fringe) {
        // The band's text lines after the first (the first when n = 1).
        const int first = s.n >= 2 ? bandFirst + 1 : bandFirst;
        int lines = 0, some = 0;
        for (int y = std::max(first, 0); y < s.bottom && y < 192; ++y) {
            ++lines;
            const auto i = static_cast<std::size_t>(y);
            const bool dotsReachDecoder = ntsc || !f.lines[i].trap;
            if (d[i].gain >= 0.5f && dotsReachDecoder) ++some;
        }
        return 2 * some > lines ? kFringeSlight : kFringeNone;
    }
    const int jFirst = kJudgedFirst + s.k;
    const int jLast = s.bottom == 192 ? std::min(kJudgedLast, bandFirst - 1) : kJudgedLast;
    int lastOff = -1, grey = 0, inverted = 0;
    const auto count = [&](int y) {
        const LineColour& c = d[static_cast<std::size_t>(y)];
        if (normalLine(c)) return false;
        ++(invertedLine(c) ? inverted : grey);
        return true;
    };
    for (int y = jFirst; y <= jLast; ++y)
        if (count(y)) lastOff = y;
    if (lastOff < 0) return kAnsAllColour;
    int base = 0;
    if (lastOff == jLast) {
        bool stripOff = false;
        for (int y = kStripFirst; y <= kStripLast; ++y)
            stripOff = !normalLine(d[static_cast<std::size_t>(y)]) || stripOff;
        if (stripOff)
            for (int y = kStripFirst; y <= kStripLast; ++y) count(y);
        base = stripOff ? kAnsWhole : kAnsBelow;
    } else {
        base = 4 * (lastOff + 1 - kExitLine);
    }
    if (invertedLines) *invertedLines = inverted;
    const int what = inverted == 0 ? kWhatGrey : grey == 0 ? kWhatHues : kWhatBoth;
    return base + what;
}

// ── The pinned facts (tests/colour_burst_test.cpp), as constraints ─────────
// Helpers restated from that test, so the frames are the same.

std::vector<TextEdge> textInHbl(int y0, int y1, int on, int off)
{
    std::vector<TextEdge> e;
    for (int y = y0; y < y1; ++y) {
        e.push_back({at(y, on), true});
        e.push_back({at(y, off), false});
    }
    return e;
}

ColourBurstFrame frameOf(const std::vector<TextEdge>& e, int lines, bool textStart = false)
{
    return computeColourBurst(textStart, e.data(), e.size(), lines);
}

// colour_burst_test.cpp palPicture: TEXT on every line from 16 lines before
// the picture down to `lastLine`.
ColourBurstFrame palPictureFrame(int on, int off, int lastLine = 191)
{
    std::vector<TextEdge> e = textInHbl(0, lastLine + 1, on, off);
    const std::vector<TextEdge> lead = textInHbl(kPalLines - 16, kPalLines, on, off);
    e.insert(e.begin(), lead.begin(), lead.end());
    return frameOf(e, kPalLines);
}

struct Run {
    std::array<LineChroma, 192> out{};
    std::array<LineColour, 192> d{};
};

Run run(const ColourBurstFrame& f, PalMonitor m, const Tuning& t)
{
    Run r;
    monitorLineChroma(f, VideoStandard::PAL, r.out, &r.d, m, 0, &t.pal, &t.philips);
    return r;
}

bool allFrom24(const Run& r, LineChroma c)
{
    for (int y = 24; y < 192; ++y)
        if (r.out[static_cast<std::size_t>(y)] != c) return false;
    return true;
}

int firstLine(const Run& r, int from, bool (*cond)(const LineColour&))
{
    for (int y = from; y < 192; ++y)
        if (cond(r.d[static_cast<std::size_t>(y)])) return y;
    return 999;
}

// The frames, built once (they do not depend on the tuning).
struct FactFrames {
    // testPalDecoder: the photographed settings and the ones either side.
    ColourBurstFrame s2, s1, s0, s3, s4a, s4b;
    ColourBurstFrame run2to151, run1to40;
    ColourBurstFrame lead15, lead16;             // 2-state bursts from 15 / 16 lines above
    std::array<ColourBurstFrame, 3> briefLoss;   // ends 12, 15, 16
    // testPalDecoder, the CM8802 block.
    ColourBurstFrame phOneGap, phFortyBursts, phGaps211;
    FactFrames()
    {
        s2  = palPictureFrame(2, 14);
        s1  = palPictureFrame(3, 15);
        s0  = palPictureFrame(4, 16);
        s3  = palPictureFrame(1, 13);
        s4a = palPictureFrame(0, 12);
        s4b = palPictureFrame(7, 11);
        run2to151 = palPictureFrame(2, 14, 151);
        run1to40  = palPictureFrame(3, 15, 40);
        for (int lead : {15, 16}) {
            std::vector<TextEdge> e = textInHbl(kPalLines - lead, kPalLines, 2, 14);
            const auto pic = textInHbl(0, 192, 2, 14);
            e.insert(e.end(), pic.begin(), pic.end());
            (lead == 15 ? lead15 : lead16) = frameOf(e, kPalLines);
        }
        const int ends[3] = {12, 15, 16};
        for (std::size_t i = 0; i < 3; ++i)
            briefLoss[i] = frameOf({{at(120, 4), true}, {at(121, ends[i]), false}}, kPalLines);
        phOneGap = frameOf(textInHbl(120, 121, 4, 16), kPalLines);
        phFortyBursts = frameOf({{at(100, 30), false}, {at(140, 30), true}}, kPalLines, true);
        std::vector<TextEdge> e = textInHbl(40, 42, 4, 16);
        const auto g1 = textInHbl(80, 81, 4, 16), g2 = textInHbl(120, 121, 4, 16);
        e.insert(e.end(), g1.begin(), g1.end());
        e.insert(e.end(), g2.begin(), g2.end());
        phGaps211 = frameOf(e, kPalLines);
    }
};

const FactFrames& factFrames()
{
    static const FactFrames f;
    return f;
}

bool jvcFacts(const Tuning& t, const char** failed)
{
    const FactFrames& f = factFrames();
    const auto jvc = PalMonitor::JvcTm1010pn;
    const auto fail = [&](const char* what) { if (failed) *failed = what; return false; };
    // testPalDecoder — [A] real PAL //e + JVC TM-1010PN, photographs of
    // 2026-11-28: a TEXT period ending on hpos 14 kills, on 15 inverts R-Y,
    // on 16 (no burst) kills; on 13, 12, 11 the picture is untouched.
    if (!allFrom24(run(f.s2, jvc, t), LineChroma::Killed))
        return fail("testPalDecoder: 2-state bursts kill the colour ([A] 2026-11-28)");
    if (!allFrom24(run(f.s1, jvc, t), LineChroma::VInverted))
        return fail("testPalDecoder: 1-state bursts invert R-Y ([A] 2026-11-28)");
    if (!allFrom24(run(f.s0, jvc, t), LineChroma::Killed))
        return fail("testPalDecoder: no burst kills the colour ([A] 2026-11-28)");
    if (!allFrom24(run(f.s3, jvc, t), LineChroma::Normal) ||
        !allFrom24(run(f.s4a, jvc, t), LineChroma::Normal) ||
        !allFrom24(run(f.s4b, jvc, t), LineChroma::Normal))
        return fail("testPalDecoder: TEXT ending on hpos 11-13 leaves the colour ([A] 2026-11-28)");
    // testPalDecoder — [A] photographs: after 2-state lines to 151, colour
    // back at half rise on 158.3 +- 1 (the test's band: 157-160).
    {
        const Run r = run(f.run2to151, jvc, t);
        for (int y = 24; y <= 151; ++y)
            if (r.d[static_cast<std::size_t>(y)].gain != 0.0f)
                return fail("testPalDecoder: a 2-state run to 151 is grey to its end ([A])");
        const int back = firstLine(r, 152, [](const LineColour& c) { return c.gain >= 0.5f; });
        if (back < 157 || back > 160)
            return fail("testPalDecoder: colour back at 157-160 after a 2-state run to 151 ([A] 158.3)");
    }
    // testPalDecoder — [A] photographs: after 1-state lines to 40, negated
    // colour gone at 43-46 (44.3), normal from 54-58 (56.2), and no second
    // band of inverted colour once it has gone.
    {
        const Run r = run(f.run1to40, jvc, t);
        const int off = firstLine(r, 41, [](const LineColour& c) { return c.gain < 0.5f; });
        const int normal = firstLine(r, 41, [](const LineColour& c) { return c.gain >= 0.5f && c.v > 0.5f; });
        if (off < 43 || off > 46)
            return fail("testPalDecoder: negated colour ends at 43-46 after a 1-state run to 40 ([A] 44.3)");
        if (normal < 54 || normal > 58)
            return fail("testPalDecoder: normal colour from 54-58 after a 1-state run to 40 ([A] 56.2)");
        bool gone = false;
        for (int y = 41; y < 192; ++y) {
            const LineColour& c = r.d[static_cast<std::size_t>(y)];
            if (c.gain == 0.0f) gone = true;
            else if (gone && c.v < 0.0f)
                return fail("testPalDecoder: no second band of inverted colour after a 1-state run");
        }
        if (!gone) return fail("testPalDecoder: the colour goes after a 1-state run to 40");
    }
    // testPalDecoder — a locked JVC keeps its colour across one burst-less
    // line whatever the next line carries (BurstMonitor.cpp PalDecoder: "a
    // missing burst followed by a short one leaves the picture coloured").
    for (const ColourBurstFrame& gap : f.briefLoss) {
        const Run r = run(gap, jvc, t);
        for (int y = 119; y < 145; ++y)
            if (r.d[static_cast<std::size_t>(y)].gain < 0.95f)
                return fail("testPalDecoder: one burst-less line keeps the colour (locked JVC)");
        if (r.out[124] != LineChroma::Normal)
            return fail("testPalDecoder: one burst-less line keeps the colour (locked JVC)");
    }
    // NOT in colour_burst_test.cpp, but [A] all the same (BurstMonitor.h
    // PalDecoder, the photographs' table): with 2-state bursts from 16 lines
    // above the picture the killer acts by its first line, and a 15-line
    // lead "does not suffice" (a trace of colour, gain 0.077, on line 0).
    // Without it a fit moved kIdentLines by about 5 % and broke that report.
    if (run(f.lead16, jvc, t).d[0].gain != 0.0f)
        return fail("PalDecoder header: 2-state bursts from 16 lines above kill by line 0 ([A])");
    if (!(run(f.lead15, jvc, t).d[0].gain > 0.0f))
        return fail("PalDecoder header: a 15-line lead of 2-state bursts leaves a trace on line 0 ([A])");
    // NOT constraints, though the test pins them: they are the model's own
    // predictions ([F]), which the quick test exists to check — the parity
    // rule for runs of N burst-less lines (testPalDecoder, "every odd N from
    // 3 on"), the cut shorter than the fade (testShortCut), the walk
    // (testUnsettledWalk, testLateSettling).
    return true;
}

bool philipsFacts(const Tuning& t, const char** failed)
{
    const FactFrames& f = factFrames();
    const auto ph = PalMonitor::PhilipsCm8802;
    const auto fail = [&](const char* what) { if (failed) *failed = what; return false; };
    // testPalDecoder, the CM8802 block — [D] AccurApple @ 15ed7739, its
    // author's rules and real-CRT checks (BurstMonitor.h PhilipsCm8802).
    if (!allFrom24(run(f.s2, ph, t), LineChroma::Normal) ||
        !allFrom24(run(f.s1, ph, t), LineChroma::Normal))
        return fail("testPalDecoder: CM8802, shortened bursts count as bursts ([D])");
    {
        const Run r = run(f.phOneGap, ph, t);
        for (int y = 0; y < 192; ++y)
            if (r.out[static_cast<std::size_t>(y)] != LineChroma::Killed)
                return fail("testPalDecoder: CM8802, an odd number of burst-less lines cuts the frame ([D])");
    }
    if (run(f.phFortyBursts, ph, t).out[120] != LineChroma::Killed)
        return fail("testPalDecoder: CM8802, 40 burst lines are too few ([D] 32 killed, 76 kept)");
    {
        const Run r = run(f.phGaps211, ph, t);
        if (r.out[20] != LineChroma::Normal || r.out[60] != LineChroma::Normal ||
            r.out[100] != LineChroma::VInverted || r.out[150] != LineChroma::Normal)
            return fail("testPalDecoder: CM8802, gaps of 2, 1, 1 lines: right right inverted right ([D])");
    }
    return true;
}

struct ParamDef {
    TuningParam p;
    float PalDecoderTuning::* f;
    int PhilipsTuning::* i;
};

// The search box of each constant ([F] a bound of the search, chosen wide
// around the fitted value; not a physical claim). kIdentHigh stays under a
// full line's ident (0.42, ColourBurst.h): above it a recharge never ends.
const ParamDef kParams[] = {
    {{"kIdentLines",    Model::Jvc, 1.0,   20.0,  false}, &PalDecoderTuning::identLines,   nullptr},
    {{"kIdentLow",      Model::Jvc, 0.005, 0.40,  false}, &PalDecoderTuning::identLow,     nullptr},
    {{"kIdentHigh",     Model::Jvc, 0.02,  0.41,  false}, &PalDecoderTuning::identHigh,    nullptr},
    {{"kRecharge",      Model::Jvc, 0.01,  0.60,  false}, &PalDecoderTuning::recharge,     nullptr},
    {{"kOn",            Model::Jvc, 0.005, 0.40,  false}, &PalDecoderTuning::on,           nullptr},
    {{"kOff",           Model::Jvc, 0.005, 0.40,  false}, &PalDecoderTuning::off,          nullptr},
    {{"kSatRampLines",  Model::Jvc, 1.0,   40.0,  false}, &PalDecoderTuning::satRampLines, nullptr},
    {{"kSatThreshold",  Model::Jvc, 0.0,   0.98,  false}, &PalDecoderTuning::satThreshold, nullptr},
    {{"kCutLines",      Model::Jvc, 0.5,   30.0,  false}, &PalDecoderTuning::cutLines,     nullptr},
    {{"kMinBurstLines", Model::Philips, 1.0, 311.0, true}, nullptr, &PhilipsTuning::minBurstLines},
    {{"kIdentLock",     Model::Philips, 1.0, 64.0,  true}, nullptr, &PhilipsTuning::identLock},
    {{"kIdentSlow",     Model::Philips, 1.0, 200.0, true}, nullptr, &PhilipsTuning::identSlow},
};
constexpr int kParamCount = static_cast<int>(sizeof kParams / sizeof kParams[0]);

} // namespace

bool validScreen(const BandScreen& s)
{
    return s.n >= 0 && s.n <= 60 && s.g >= -2 && s.g <= 16 && s.e >= -2 && s.e <= 16 &&
           s.t >= 14 && s.t <= 24 && s.t >= s.g + 4 && s.k >= 0 && s.k <= 16 &&
           (s.bottom == 96 || s.bottom == 192);
}

ColourBurstFrame bandFrame(const BandScreen& s, int scanlines)
{
    std::vector<TextEdge> e;
    const std::int64_t frameCycles = 65 * static_cast<std::int64_t>(scanlines);
    // A negative hpos is on the line before: cycle = line*65 + hpos, wrapped
    // into the frame.
    const auto put = [&](int line, int hpos, bool text) {
        const std::int64_t c = (static_cast<std::int64_t>(line) * 65 + hpos) % frameCycles;
        e.push_back({static_cast<std::uint64_t>(c < 0 ? c + frameCycles : c), text});
    };
    if (s.n > 0) {
        const int first = s.bottom - s.n;
        if (!s.kept) {
            put(first, s.entryBefore ? s.g : s.t, true);
        } else {
            if (s.entryBefore) put(first, s.g, true);   // that line's burst lost
            put(first, s.t, true);
            for (int y = first + 1; y < s.bottom; ++y) {
                put(y, s.g, false);
                put(y, s.t, true);
            }
        }
        if (s.bottom != kVblLine) put(s.bottom, s.e, false);
    }
    put(kVblLine, std::min(s.g, s.e), false);   // the base state, every frame
    return computeColourBurst(false, e.data(), e.size(), scanlines);
}

int predictAnswer(const BandScreen& s, Model m, const Tuning* tuning, int* invertedLines)
{
    const ColourBurstFrame f = bandFrame(s, m == Model::Ntsc ? kNtscLines : kPalLines);
    return answerOf(s, f, m, tuning, invertedLines);
}

bool answersAgree(const BandScreen& s, int human, int model, int modelInvertedLines)
{
    if (s.fringe) {
        if (human == kFringeNotSure || human == kFringeSkipped) return true;
        if (human < kFringeNone || human > kFringeSkipped) return false;
        const bool h = human == kFringeSlight || human == kFringeStrong;
        const bool p = model == kFringeSlight || model == kFringeStrong;
        return h == p;
    }
    const Where hw = whereOf(human), mw = whereOf(model);
    if (hw == Where::NotSure || hw == Where::Skipped) return true;
    if (hw == Where::Invalid || mw == Where::Invalid) return false;
    // WHERE. A marker at most kLineTolerance lines down is within the reading
    // of "all in colour": the model's one R-Y-cancelled line after a single
    // burst-less line (the delay line averaging the two switch signs, v = 0)
    // is a hue shift on one line, not a band.
    const auto nearTop = [](int v) { return markerOf(v) >= 0 && markerOf(v) <= kLineTolerance; };
    if ((hw == Where::AllColour && nearTop(model)) || (mw == Where::AllColour && nearTop(human)))
        return true;
    if (hw != mw) return false;
    if (hw == Where::Marker && std::abs(markerOf(human) - markerOf(model)) > kLineTolerance)
        return false;
    // WHAT, where both are disturbed and the tester is sure of it.
    const int hWhat = whatOf(human), mWhat = whatOf(model);
    if (hWhat < 0 || mWhat < 0 || hWhat == kWhatNotSure) return true;
    if (hWhat == mWhat) return true;
    // A model "both" whose inverted part is one line: a one-line hue shift is
    // easily missed, so "grey" agrees too.
    return mWhat == kWhatBoth && modelInvertedLines == 1 && hWhat == kWhatGrey;
}

bool pinnedFactsHold(const Tuning& t, Model m, const char** failed)
{
    if (failed) *failed = nullptr;
    switch (m) {
        case Model::Jvc:     return jvcFacts(t, failed);
        case Model::Philips: return philipsFacts(t, failed);
        case Model::Ntsc:    break;
    }
    return true;
}

int tuningParamCount() { return kParamCount; }

const TuningParam& tuningParam(int i) { return kParams[i].p; }

int findTuningParam(const char* name)
{
    if (!name) return -1;
    for (int i = 0; i < kParamCount; ++i) {
        const char* full = kParams[i].p.name;
        if (std::strcmp(name, full) == 0 || std::strcmp(name, full + 1) == 0) return i;
    }
    return -1;
}

double getTuningParam(const Tuning& t, int i)
{
    const ParamDef& d = kParams[i];
    return d.f ? static_cast<double>(t.pal.*d.f) : static_cast<double>(t.philips.*d.i);
}

void setTuningParam(Tuning& t, int i, double v)
{
    const ParamDef& d = kParams[i];
    if (d.f) t.pal.*d.f = static_cast<float>(v);
    else     t.philips.*d.i = static_cast<int>(v < 0.0 ? v - 0.5 : v + 0.5);
}

bool tuningConsistent(const Tuning& t)
{
    return t.pal.off <= t.pal.on && t.pal.identLow > 0.0f && t.pal.identLines > 0.0f &&
           t.pal.satThreshold < 1.0f && t.pal.satRampLines > 0.0f && t.pal.cutLines > 0.0f &&
           t.pal.identHigh > 0.0f && t.pal.recharge > 0.0f &&
           t.philips.identLock >= 1 && t.philips.identSlow >= 1;
}

} // namespace pom2::calib
