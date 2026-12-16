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

// Pins the per-scanline colour burst (ColourBurst.h) and the two monitor
// models that answer it (BurstMonitor.h) on synthetic TEXT edge lists:
//   1. no edge: a full burst (TEXT off) or none (TEXT on) on every line;
//   2. the window is hpos 13-16 and sees TEXT one state after the access
//      that threw it — a TEXT period ending on hpos 14 leaves two states,
//      one ending on 15 one (hpos 16), on 16 none; the R-Y swing through
//      the TCA650 reversal is ~0 for two states and inverted for one;
//   3. a TEXT pulse inside the window cuts the burst in two (two CLRGATE'
//      falls = two PAL V toggles);
//   4. the ][ before Revision 7 gates hpos 17-20, a Revision 0 ][ never;
//   5. the NTSC killer (GSSquared's AppleColor fit): colour holds 131 lines
//      after 100 full-burst lines, and an isolated burst-less line keeps it;
//   6. the PAL decoder (H/2 identification, bistable, killer, saturation
//      recovery, delay line): 2-state bursts: the killer acts; 1-state
//      bursts: R-Y inverted; no burst: the killer acts; TEXT ending on hpos
//      11-13: normal; after a run, colour comes back late, per line, within
//      the bands measured on the photographs.

#include "BurstMonitor.h"
#include "ColourBurst.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

using namespace pom2;

namespace {

constexpr int kPal = 312, kNtsc = 262;

uint64_t at(int line, int hpos) { return static_cast<uint64_t>(line) * 65 + hpos; }

// TEXT on at `on`, off at `off` (hpos) on every line in [y0, y1).
std::vector<TextEdge> textInHbl(int y0, int y1, int on, int off)
{
    std::vector<TextEdge> e;
    for (int y = y0; y < y1; ++y) {
        e.push_back({at(y, on), true});
        e.push_back({at(y, off), false});
    }
    return e;
}

ColourBurstFrame frameOf(const std::vector<TextEdge>& e, int lines, bool textStart = false,
                         const BurstRules& r = kBurstIIe)
{
    return computeColourBurst(textStart, e.data(), e.size(), lines, r);
}

void testNoEdges()
{
    auto f = frameOf({}, kPal);
    assert(f.allFull && !f.allNone && f.lineCount == kPal);
    assert(f.lines[100].mask == 0xF && f.lines[100].falls == 1);
    f = frameOf({}, kNtsc, true);
    assert(f.allNone && !f.allFull && f.lines[5].states() == 0 && f.lines[5].falls == 0);
    std::printf("  ok: no edge, full burst / none\n");
}

void testWindowAndLag()
{
    // Off on hpos 14 -> the gate sees it from hpos 15: two states.
    auto f = frameOf(textInHbl(10, 11, 2, 14), kPal);
    assert(f.lines[10].mask == 0xC && f.lines[10].states() == 2 && f.lines[10].falls == 1);
    assert(f.lines[9].states() == 4 && f.lines[11].states() == 4);
    assert(!f.allFull && !f.allNone);
    // One cycle later: one state (hpos 16).
    f = frameOf(textInHbl(10, 11, 3, 15), kPal);
    assert(f.lines[10].mask == 0x8 && f.lines[10].falls == 1);
    // Off on hpos 16: none, and no CLRGATE' fall.
    f = frameOf(textInHbl(10, 11, 4, 16), kPal);
    assert(f.lines[10].mask == 0 && f.lines[10].falls == 0);
    // Off on hpos 13: three states; on 12 or before: the burst is whole.
    f = frameOf(textInHbl(10, 11, 1, 13), kPal);
    assert(f.lines[10].mask == 0xE);
    f = frameOf(textInHbl(10, 11, 1, 12), kPal);
    assert(f.lines[10].states() == 4);
    // TEXT on at hpos 13 (seen from 14) truncates the end: state 13 alone.
    f = frameOf({{at(10, 13), true}, {at(10, 40), false}}, kPal);
    assert(f.lines[10].mask == 0x1 && f.lines[10].falls == 1);
    std::printf("  ok: window hpos 13-16, TEXT seen 1 state late\n");
}

void testIdent()
{
    // The R-Y swing through the TCA650 reversal (kVSwitchTauStates).
    auto f = frameOf(textInHbl(10, 13, 2, 14), kPal);   // 2 states
    const float full = f.lines[0].ident, two = f.lines[10].ident;
    f = frameOf(textInHbl(10, 11, 3, 15), kPal);
    const float one = f.lines[10].ident;
    f = frameOf(textInHbl(10, 11, 1, 13), kPal);
    const float three = f.lines[10].ident;
    std::printf("  ident: full %.3f, 3 states %.3f, 2 states %.3f, 1 state %.3f\n",
                full, three, two, one);
    assert(full > 0.4f && full < 0.45f);
    assert(three > 0.15f);
    assert(two > 0.0f && two < 0.03f && "2 states: almost no swing");
    assert(one < -0.05f && "1 state: the swing reads the previous phase");
}

void testPulseInsideWindow()
{
    // Off before, on at 13 (seen 14), off at 14 (seen 15): states 13, 15, 16.
    auto f = frameOf({{at(20, 13), true}, {at(20, 14), false}}, kPal);
    assert(f.lines[20].mask == 0xD && f.lines[20].falls == 2);
    std::printf("  ok: a TEXT pulse inside the window = two gate falls\n");
}

void testOldBoards()
{
    // Pre-Revision 7: hpos 17-20. An off at 15 (seen 16) leaves them all.
    auto f = frameOf(textInHbl(30, 31, 3, 15), kNtsc, false, kBurstIIPreRev7);
    assert(f.lines[30].states() == 4);
    f = frameOf(textInHbl(30, 31, 3, 19), kNtsc, false, kBurstIIPreRev7);   // seen 20
    assert(f.lines[30].mask == 0x8);
    // Revision 0: the burst is there in TEXT mode too.
    f = frameOf({}, kNtsc, true, kBurstIIRev0);
    assert(f.allFull);
    std::printf("  ok: ][ before Revision 7, and Revision 0\n");
}

void testNtscKiller()
{
    NtscColourKiller k;
    LineBurst full{0xF, 1, 0.0f}, none{0, 0, 0.0f};
    for (int i = 0; i < 100; ++i) k.observe(full);
    assert(k.colour);
    int held = 0;
    while (k.observe(none)) ++held;
    // [D] GSSquared @ e569985e AppleColorKiller.hpp: "100 full-burst lines
    // then text: color holds 131 lines".
    assert(held == 131);
    // A burst wholly before the gate (hpos 13-14) is no burst to it.
    NtscColourKiller k2;
    for (int i = 0; i < 300; ++i) k2.observe(LineBurst{0x3, 1, 0.0f});
    assert(!k2.colour);

    // An isolated burst-less line in a frame keeps its colour.
    std::array<LineChroma, 192> out{};
    monitorLineChroma(frameOf(textInHbl(100, 101, 4, 16), kNtsc), VideoStandard::NTSC, out);
    for (int y = 0; y < 192; ++y) assert(out[static_cast<std::size_t>(y)] == LineChroma::Normal);
    // Every visible line burst-less: the killer acts part-way down.
    monitorLineChroma(frameOf(textInHbl(0, 192, 4, 16), kNtsc), VideoStandard::NTSC, out);
    assert(out[0] == LineChroma::Normal && out[191] == LineChroma::Killed);
    int firstKilled = -1;
    for (int y = 0; y < 192 && firstKilled < 0; ++y)
        if (out[static_cast<std::size_t>(y)] == LineChroma::Killed) firstKilled = y;
    std::printf("  ok: NTSC killer (colour off from line %d of a burst-less picture)\n",
                firstKilled);
    // Full-time TEXT: no colour anywhere.
    monitorLineChroma(frameOf({}, kNtsc, true), VideoStandard::NTSC, out);
    assert(out[0] == LineChroma::Killed && out[191] == LineChroma::Killed);
}

// A TEXT period on every line from 16 lines before the picture to its end
// (the blanking lines before the picture carry it too).
std::array<LineChroma, 192> palPicture(int on, int off, int lastLine = 191,
                                       std::array<LineColour, 192>* detail = nullptr,
                                       PalMonitor monitor = PalMonitor::JvcTm1010pn)
{
    std::vector<TextEdge> e = textInHbl(0, lastLine + 1, on, off);
    std::vector<TextEdge> lead = textInHbl(kPal - 16, kPal, on, off);
    e.insert(e.begin(), lead.begin(), lead.end());
    std::array<LineChroma, 192> out{};
    monitorLineChroma(frameOf(e, kPal), VideoStandard::PAL, out, detail, monitor);
    return out;
}

int firstLine(const std::array<LineColour, 192>& d, int from, bool (*cond)(const LineColour&))
{
    for (int y = from; y < 192; ++y)
        if (cond(d[static_cast<std::size_t>(y)])) return y;
    return 999;
}

// From line 24: the decoder settles within the first ~40 lines of a run that
// starts 16 lines above the picture (the photographs show it settled where
// their picture content starts, line ~20).
void assertAll(const std::array<LineChroma, 192>& out, LineChroma c, const char* what)
{
    for (int y = 24; y < 192; ++y)
        if (out[static_cast<std::size_t>(y)] != c) {
            std::printf("  line %d: %d, wanted %d (%s)\n", y,
                        int(out[static_cast<std::size_t>(y)]), int(c), what);
            assert(false);
        }
}

void testPalDecoder()
{
    // The two photographed settings, and the ones either side.
    assertAll(palPicture(2, 14), LineChroma::Killed,    "2 states: killer");
    assertAll(palPicture(3, 15), LineChroma::VInverted, "1 state: R-Y inverted");
    assertAll(palPicture(4, 16), LineChroma::Killed,    "no burst: killer");
    // The lag, bounded on both sides by photographs ([A] 2026-11-28): the
    // TEXT period ending on hpos 13, 12 and 11 all look like an untouched
    // picture; 14 kills the colour, 15 negates R-Y.
    assertAll(palPicture(1, 13), LineChroma::Normal,    "hpos 13 (3 states): colour");
    assertAll(palPicture(0, 12), LineChroma::Normal,    "hpos 12 (4 states): colour");
    assertAll(palPicture(7, 11), LineChroma::Normal,    "hpos 11 (4 states): colour");

    // The killer is per line, and colour comes back late ([A] photographs):
    // after a run of 2-state lines ending on line 151, full bursts bring
    // colour back ~7 lines later (measured 158.3 +- 1 at half rise); after a
    // run of 1-state lines ending on line 40, the negated colour holds ~3
    // lines (44.3), grey follows, normal colour from ~56.
    std::array<LineColour, 192> d{};
    palPicture(2, 14, 151, &d);
    const int back = firstLine(d, 152, [](const LineColour& c) { return c.gain >= 0.5f; });
    for (int y = 24; y <= 151; ++y) assert(d[static_cast<std::size_t>(y)].gain == 0.0f);
    std::printf("  2-state run to 151: colour back at %d (photo: 158.3)\n", back);
    assert(back >= 157 && back <= 160);
    palPicture(3, 15, 40, &d);
    const int off = firstLine(d, 41, [](const LineColour& c) { return c.gain < 0.5f; });
    const int normal = firstLine(d, 41, [](const LineColour& c) { return c.gain >= 0.5f && c.v > 0.5f; });
    std::printf("  1-state run to 40: negated until %d (photo 44.3), normal from %d (photo 56.2)\n",
                off, normal);
    // The identification's recharge (BurstMonitor.h, 2026-12-04): the flip-
    // flop toggles at its end, so the grey lasts — a correction at the low
    // crossing gave normal colour from 51. The negated colour fades out
    // (kCutLines, 2026-12-05): gone at 44, where the photographs hold it to
    // 44.3; it ended at once, at 41, before.
    // 43, not 41: an instant cut (41, the model before the fade) must fail.
    assert(off >= 43 && off <= 46 && normal >= 54 && normal <= 58);
    // And once the colour has gone, no negated colour comes back before the
    // normal one: the recharge is muted. The first version of the day showed
    // eight lines of it (47-54), which no photograph has.
    {
        bool gone = false;
        for (int y = 41; y < 192; ++y) {
            const LineColour& c = d[static_cast<std::size_t>(y)];
            if (c.gain == 0.0f) gone = true;
            else if (gone) assert(c.v >= 0.0f && "no second band of inverted colour");
        }
        assert(gone);
    }

    // The other PAL monitor: the Philips CM8802 as AccurApple's author
    // modelled his own (BurstMonitor.h PhilipsCm8802, [D]). A frame's answer,
    // not a line's; any burst counts, however short.
    const auto ph = PalMonitor::PhilipsCm8802;
    // Shortened bursts on every line: they "have a burst" — normal colour,
    // where the JVC kills (2 states) and inverts (1 state).
    assertAll(palPicture(2, 14, 191, nullptr, ph), LineChroma::Normal, "CM8802: 2 states");
    assertAll(palPicture(3, 15, 191, nullptr, ph), LineChroma::Normal, "CM8802: 1 state");
    {
        std::array<LineChroma, 192> o{};
        std::array<LineColour, 192> dd{};
        // One burst-less line: an ODD number without burst — the whole frame
        // is cut, line 0 included.
        monitorLineChroma(frameOf(textInHbl(120, 121, 4, 16), kPal), VideoStandard::PAL, o, &dd, ph);
        for (int y = 0; y < 192; ++y) assert(o[static_cast<std::size_t>(y)] == LineChroma::Killed);
        // Fewer than 50 burst lines in the frame: cut. TEXT from the frame's
        // start, graphics for 40 lines only.
        monitorLineChroma(frameOf({{at(100, 30), false}, {at(140, 30), true}}, kPal, true),
                          VideoStandard::PAL, o, &dd, ph);
        assert(o[120] == LineChroma::Killed && "40 burst lines: too few");
        // Bands of graphics separated by 2, 1 and 1 burst-less lines (an even
        // number: colour stays): right, right, INVERTED, right — the author's
        // real-CRT check ("blue, blue, mauve, blue"). The 2-line gap leaves
        // the switches in step, each 1-line gap flips them.
        std::vector<TextEdge> e = textInHbl(40, 42, 4, 16);
        auto g1 = textInHbl(80, 81, 4, 16), g2 = textInHbl(120, 121, 4, 16);
        e.insert(e.end(), g1.begin(), g1.end());
        e.insert(e.end(), g2.begin(), g2.end());
        monitorLineChroma(frameOf(e, kPal), VideoStandard::PAL, o, &dd, ph);
        assert(o[20] == LineChroma::Normal && o[60] == LineChroma::Normal);
        assert(o[100] == LineChroma::VInverted && o[150] == LineChroma::Normal);
        std::printf("  ok: Philips CM8802 (whole-frame killer, parity, 2-1-1 gaps: right right inverted right)\n");
    }

    // A locked JVC maintains colour across a brief loss of burst,
    // whether the following line has one, zero or four burst states.
    std::array<LineChroma, 192> out{};
    for (int end : {12, 15, 16}) {
        const auto gap = frameOf({{at(120, 4), true}, {at(121, end), false}}, kPal);
        monitorLineChroma(gap, VideoStandard::PAL, out, &d);
        for (int y = 119; y < 145; ++y) assert(d[y].gain >= 0.95f);
        assert(out[124] == LineChroma::Normal);
    }
    // [F] The model's prediction for a run of N burst-less lines (TEXT over
    // the whole window, no CLRGATE' fall) between full bursts — BurstMonitor.cpp
    // and DEV.md § Colour burst per scanline say it: N = 1 is held, every
    // even N is back in step, every odd N from 3 on is an identification
    // error with a grey band after the run. Pinned so the sentence stays
    // true of the code; no photograph covers N > 2.
    for (int n = 1; n <= 9; ++n) {
        const auto run = frameOf({{at(120, 4), true}, {at(120 + n, 4), false}}, kPal);
        monitorLineChroma(run, VideoStandard::PAL, out, &d);
        int grey = 0;
        for (int y = 120 + n; y < 120 + n + 30; ++y) grey += d[y].gain < 0.5f;
        assert((n >= 3 && (n & 1)) ? grey >= 10 : grey == 0);
    }
    // Text on top, graphics below: the decoder takes a few lines to find
    // colour again (and the bistable), then it is normal.
    monitorLineChroma(frameOf({{at(80, 30), false}}, kPal, true), VideoStandard::PAL, out);
    assert(out[100] == LineChroma::Normal);
    std::printf("  ok: PAL decoder (2 states killed, 1 inverted, 0 killed, 3+ normal)\n");
}

// A burst pattern the JVC model does not settle on (BurstMonitor.h header):
// TEXT over the burst on every third line. The monitor's state walks from
// frame to frame; the picture is that frame's step of the walk, so it moves
// with the emulated frame's number and comes round — and a frame painted
// twice is the same picture. A pattern the monitor settles on does not move.
void testUnsettledWalk()
{
    std::vector<TextEdge> e;
    for (int y = 0; y < 312; y += 3) {
        const auto g = textInHbl(y, y + 1, 4, 16);
        e.insert(e.end(), g.begin(), g.end());
    }
    const ColourBurstFrame third = frameOf(e, kPal);
    using Out = std::array<LineChroma, 192>;
    std::vector<Out> shots(40);
    for (std::uint32_t n = 0; n < 40; ++n)
        monitorLineChroma(third, VideoStandard::PAL, shots[n], nullptr, PalMonitor::JvcTm1010pn, n);
    Out again{};
    monitorLineChroma(third, VideoStandard::PAL, again, nullptr, PalMonitor::JvcTm1010pn, 5);
    assert(again == shots[5] && "a frame painted twice is the same picture");
    assert(shots[1] != shots[0] && "the pattern moves from one frame to the next");
    int period = 0;
    for (int p = 1; p < 40 && !period; ++p) {
        bool all = true;
        for (int n = 0; n + p < 40; ++n) all = all && shots[size_t(n)] == shots[size_t(n + p)];
        if (all) period = p;
    }
    std::printf("  unsettled pattern (TEXT every third line): comes round after %d frames\n", period);
    assert(period > 1 && "the walk comes round");

    // Settled patterns: the frame's number changes nothing. `lead`: TEXT over
    // the burst from 20 lines above the picture (the frame's last lines) down
    // to line `to`.
    const auto lead = [](int to, int off) {
        // (`edges`, not `e`: GCC's -Wshadow sees the enclosing function's
        // local through a lambda, Clang's does not.)
        auto edges = textInHbl(kPal - 20, kPal, 4, off);
        const auto rest = textInHbl(0, to, 4, off);
        edges.insert(edges.end(), rest.begin(), rest.end());
        std::sort(edges.begin(), edges.end(),
                  [](const TextEdge& x, const TextEdge& y) { return x.cycle < y.cycle; });
        return edges;
    };
    for (const auto& f : {frameOf(textInHbl(120, 121, 4, 16), kPal),
                          frameOf(lead(192, 15), kPal),
                          frameOf(lead(100, 16), kPal)}) {
        Out a{}, b{};
        std::array<LineColour, 192> da{}, db{};
        monitorLineChroma(f, VideoStandard::PAL, a, &da, PalMonitor::JvcTm1010pn, 0);
        monitorLineChroma(f, VideoStandard::PAL, b, &db, PalMonitor::JvcTm1010pn, 12347);   // prime: no small period divides it
        assert(a == b);
        for (std::size_t y = 0; y < 192; ++y)
            assert(da[y].gain == db[y].gain && da[y].v == db[y].v);
    }
    std::printf("  ok: an unsettled pattern walks by frame number, a settled one does not move\n");
}

// A cut shorter than the fade (a 2-state run of twelve lines in the middle of
// the picture): the colour fades while the killer acts and, the bursts back,
// climbs again from where the fade stood — it does not go on down to grey
// under full bursts (the morning's rule: grey for some lines, a few lines
// after the cut; before it: grey at once).
void testShortCut()
{
    std::array<LineChroma, 192> out{};
    std::array<LineColour, 192> d{};
    monitorLineChroma(frameOf(textInHbl(60, 72, 4, 14), kPal), VideoStandard::PAL, out, &d);
    int low = 60;
    for (int y = 60; y < 100; ++y)
        if (d[size_t(y)].gain < d[size_t(low)].gain) low = y;
    std::printf("  short cut (2-state lines 60-71): gain");
    for (int y = 68; y < 84; ++y) std::printf(" %.2f", d[size_t(y)].gain);
    std::printf("\n");
    assert(d[size_t(low)].gain > 0.05f && d[size_t(low)].gain < 0.95f && "the cut shows, and never reaches grey");
    for (int y = low; y + 1 < 110; ++y)
        assert(d[size_t(y + 1)].gain >= d[size_t(y)].gain && "after its lowest line the colour only climbs");
    assert(d[105].gain == 1.0f && d[50].gain == 1.0f);
    std::printf("  ok: a cut shorter than the fade resumes from where the fade stood\n");
}

// A frame the monitor settles on only at its fourth or fifth pass is a
// settled frame: the same picture on every frame, none showing an early state
// (the walk used to wait for the state after the third pass to come back, and
// showed it once every 64 frames).
void testLateSettling()
{
    int tried = 0;
    for (int phase = 0; phase < 5; ++phase) {
        std::vector<TextEdge> e = textInHbl(0, 0, 4, 13);
        for (int y = 0; y < kPal; ++y) {
            const auto g = textInHbl(y, y + 1, 4, (y % 5 == phase) ? 16 : 13);   // 3 states, none every fifth
            e.insert(e.end(), g.begin(), g.end());
        }
        const ColourBurstFrame f = frameOf(e, kPal);
        std::array<std::array<LineChroma, 192>, 140> shots{};
        for (std::uint32_t n = 0; n < 140; ++n)
            monitorLineChroma(f, VideoStandard::PAL, shots[n], nullptr, PalMonitor::JvcTm1010pn, n);
        int period = 0;
        for (int p = 1; p <= 70 && !period; ++p) {
            bool all = true;
            for (int n = 0; n + p < 140; ++n) all = all && shots[size_t(n)] == shots[size_t(n + p)];
            if (all) period = p;
        }
        std::printf("  3-state bursts, none every fifth line (phase %d): comes round after %d frame(s)\n",
                    phase, period);
        assert(period >= 1 && period <= 8 && "no early state shown once in a long while");
        ++tried;
    }
    assert(tried == 5);
    std::printf("  ok: a frame that settles late is shown settled\n");
}

// Cross-colour (BurstMonitor.h palCrossColour): the dot pattern left in the
// luminance, demodulated by the monitor's 4.43 MHz reference. A texture with
// no mean; nothing on a flat area; scaled by the user's amount.
void testCrossColour()
{
    std::array<std::uint8_t, 560> dots{}, flat{};
    for (int x = 0; x < 560; ++x) dots[static_cast<std::size_t>(x)] = ((x >> 1) & 1) ? 1 : 0;   // 2 lit in 4
    flat.fill(1);
    std::array<float, 560> u{}, v{};
    double peak = 0.0, meanU = 0.0, meanV = 0.0;
    for (int line = 40; line < 44; ++line) {
        palCrossColour(dots.data(), dots.data(), 560, line, u.data(), v.data());
        for (int x = 20; x < 540; ++x) {
            peak = std::max({peak, std::fabs(double(u[static_cast<std::size_t>(x)])),
                             std::fabs(double(v[static_cast<std::size_t>(x)]))});
            meanU += u[static_cast<std::size_t>(x)];
            meanV += v[static_cast<std::size_t>(x)];
        }
    }
    meanU /= 4.0 * 520.0;
    meanV /= 4.0 * 520.0;
    std::printf("  cross-colour on a 2-in-4 pattern: peak %.3f, mean %.4f / %.4f (white = 1)\n",
                peak, meanU, meanV);
    assert(peak > 0.03 && peak < 0.30 && "a visible texture, well under a colour's own chroma");
    assert(std::fabs(meanU) < 0.1 * peak && std::fabs(meanV) < 0.1 * peak && "no mean over a bar");
    // The amount is linear, and 0 is nothing.
    std::array<float, 560> u2{}, v2{};
    palCrossColour(dots.data(), dots.data(), 560, 40, u.data(), v.data(), 0.5f);
    palCrossColour(dots.data(), dots.data(), 560, 40, u2.data(), v2.data(), 1.0f);
    assert(std::fabs(u2[280] - 2.0f * u[280]) < 1e-5f);
    palCrossColour(dots.data(), dots.data(), 560, 40, u.data(), v.data(), 0.0f);
    for (int x = 0; x < 560; ++x) assert(u[static_cast<std::size_t>(x)] == 0.0f && v[static_cast<std::size_t>(x)] == 0.0f);
    // A flat area carries no pattern: nothing (away from its edges).
    palCrossColour(flat.data(), flat.data(), 560, 40, u.data(), v.data());
    for (int x = 20; x < 540; ++x)
        assert(std::fabs(u[static_cast<std::size_t>(x)]) < 1e-4f && std::fabs(v[static_cast<std::size_t>(x)]) < 1e-4f);
    std::printf("  ok: PAL cross-colour (a texture with no mean, none on a flat area, linear in its amount)\n");
}

} // namespace

int main()
{
    std::printf("colour_burst:\n");
    testNoEdges();
    testWindowAndLag();
    testIdent();
    testPulseInsideWindow();
    testOldBoards();
    testNtscKiller();
    testPalDecoder();
    testUnsettledWalk();
    testShortCut();
    testLateSettling();
    testCrossColour();
    std::printf("colour_burst OK\n");
    return 0;
}
