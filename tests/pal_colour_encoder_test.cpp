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

// Pins the PAL //e colour encoder (PalColourEncoder.h) — the circuit of
// Sather Fig. 8.6 — against the real machine:
// [A] real PAL //e + JVC TM-1010PN, photographs of 2026-12-02 (five-bar test
//     picture, private), CHROMA at its centre detent. Each bar measured on
//     two places of the screen, camera Y'UV, the camera's neutral (its tint
//     on the grey bars of the killed picture, in proportion to Y) removed.
//     The camera is not the monitor: hue survives an affine camera, chroma
//     RATIOS do, absolute saturation and the per-colour light level do not
//     — so only the first two are pinned here, with tolerances that cover
//     the two readings' spread and the white balance. Every number:
//     docs/dev/display-pal-encoder.md § PAL //e colour encoder.

#include "Apple2Display.h"
#include "BurstMonitor.h"
#include "ColourBurst.h"
#include "Memory.h"
#include "PalColourEncoder.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

// Always evaluated, whatever NDEBUG says.
#define EXPECT(cond)                                                         \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "%s:%d: EXPECT failed: %s\n", __FILE__,     \
                         __LINE__, #cond);                                   \
            std::exit(1);                                                    \
        }                                                                    \
    } while (0)

namespace {

using pom2::palenc::Yuv;
using pom2::palenc::encodeNibble;

// HGR's four colours as lo-res palette words (bit i = a dot at phase i).
constexpr unsigned kViolet = 0x3, kBlue = 0x6, kOrange = 0x9, kGreen = 0xC;

double hueDeg(const Yuv& c)
{
    const double h = std::atan2(c.v, c.u) * 180.0 / 3.14159265358979;
    return h < 0.0 ? h + 360.0 : h;
}
double chroma(const Yuv& c) { return std::hypot(c.u, c.v); }
double angleBetween(double a, double b)
{
    const double d = std::fmod(std::fabs(a - b), 360.0);
    return d > 180.0 ? 360.0 - d : d;
}
void expectHue(const char* what, const Yuv& c, double measured, double tol)
{
    const double h = hueDeg(c);
    std::printf("  %-34s model %6.1f  measured %6.1f  (tol %4.1f)\n", what, h, measured, tol);
    EXPECT(angleBetween(h, measured) <= tol);
}
// A dot pattern one 14M dot EARLIER (the half-dot delay removed): phase i -> i-1.
unsigned earlier(unsigned n) { return ((n >> 1) | (n << 3)) & 0xFu; }

} // namespace

int main()
{
    const Yuv orange = encodeNibble(kOrange), blue = encodeNibble(kBlue);
    const Yuv green  = encodeNibble(kGreen),  violet = encodeNibble(kViolet);

    // 1. The four HGR hues, switch in step. Photo readings (two places on
    //    the screen each): orange 125 (+-1), blue 300 (+-0), green 225
    //    (+-4), violet 28 (+-5). Model 119 / 299 / 214 / 34: rms 9 degrees.
    std::printf("normal lock:\n");
    expectHue("orange", orange, 125.0, 12.0);
    expectHue("blue",   blue,   300.0, 12.0);
    expectHue("green",  green,  225.0, 12.0);
    expectHue("violet", violet,  28.0, 12.0);

    // 2. Not four hues 90 degrees apart with one chroma — the NTSC picture.
    //    Opposite pairs stay opposite (the circuit is linear: a word and its
    //    complement give opposite chroma), adjacent ones do not sit at 90.
    EXPECT(angleBetween(hueDeg(orange), hueDeg(blue)) > 179.0);
    EXPECT(angleBetween(hueDeg(green), hueDeg(violet)) > 179.0);
    const double og = angleBetween(hueDeg(orange), hueDeg(green));
    std::printf("  orange->green %.1f degrees (photos 100; an NTSC-style decode: 90)\n", og);
    EXPECT(og > 93.0 && og < 112.0);

    // 3. Green and violet carry about HALF the chroma of orange and blue.
    //    Photographs 0.51 (green 29, violet 22 against orange 47, blue 51);
    //    model 0.58 — from R49 = R52 = 1k against 2.2k on the V net.
    const double ratio = (chroma(green) + chroma(violet)) / (chroma(orange) + chroma(blue));
    std::printf("  green+violet / orange+blue chroma: %.3f (photos 0.51)\n", ratio);
    EXPECT(ratio > 0.45 && ratio < 0.65);
    EXPECT(std::fabs(chroma(green) - chroma(violet)) < 1e-6);
    EXPECT(std::fabs(chroma(orange) - chroma(blue)) < 1e-6);

    // 4. The half-dot-less path: orange's dots one dot earlier are green's,
    //    blue's are violet's (photo: orange bar 228, blue bar 23).
    EXPECT(earlier(kOrange) == kGreen && earlier(kBlue) == kViolet);
    std::printf("half-dot delay removed:\n");
    expectHue("orange bar", encodeNibble(earlier(kOrange)), 228.0, 14.0);
    expectHue("blue bar",   encodeNibble(earlier(kBlue)),    23.0, 14.0);

    // 5. The monitor's switch locked inverted: BurstMonitor's R-Y factor
    //    (LineColour::v = -1) on the encoder's V — through the decoder's
    //    arithmetic, no second palette. Hues (photo: 256, 57, 137, 315). The
    //    chroma there is NOT pinned: the same photographs show the dot
    //    texture of an untrapped luminance, whose cross-colour POM2 models
    //    (BurstMonitor.h palCrossColour) with an unmeasured amount, and the
    //    bars' chroma moves by x0.7 to x2.2.
    std::printf("switch locked inverted:\n");
    auto inverted = [](Yuv c) { c.v = -c.v; return c; };
    expectHue("orange", inverted(orange), 256.0, 18.0);
    expectHue("blue",   inverted(blue),    57.0, 18.0);
    expectHue("green",  inverted(green),  137.0, 18.0);
    expectHue("violet", inverted(violet), 315.0, 18.0);

    // 6. Colour killed: grey. The four patterns have the SAME luminance in
    //    the circuit (two dots of four through the trap). The photograph's
    //    order (violet lowest) follows the bars' places on the tube: both
    //    violet bars sit at the screen's edges, and the other colours
    //    trade places between the two rows.
    for (unsigned n : {kOrange, kBlue, kGreen, kViolet})
        EXPECT(std::fabs(encodeNibble(n).y - 0.5f) < 1e-6f);
    EXPECT(encodeNibble(0xF).y == 1.0f && encodeNibble(0x0).y == 0.0f);

    // 7. No chroma for the balanced words: black, white, the two greys.
    for (unsigned n : {0x0u, 0xFu, 0x5u, 0xAu})
        EXPECT(chroma(encodeNibble(n)) < 1e-6);
    EXPECT(pom2::palenc::palette()[5] == pom2::palenc::palette()[10]);
    EXPECT(pom2::palenc::palette()[0] == 0xFF000000u);
    EXPECT(pom2::palenc::palette()[15] == 0xFFFFFFFFu);

    // 8. The shader's / OE demod's 2x2 map is the same encoder: for every
    //    word, applied to the 4-phase demod's (Un, Vn), it gives encodeNibble.
    const auto& m = pom2::palenc::chromaMatrix();
    for (unsigned n = 0; n < 16; ++n) {
        const float p0 = static_cast<float>(n & 1u), p1 = static_cast<float>((n >> 1) & 1u);
        const float p2 = static_cast<float>((n >> 2) & 1u), p3 = static_cast<float>((n >> 3) & 1u);
        const float un = 0.5f * (p1 - p3), vn = 0.5f * (p0 - p2);
        const Yuv c = encodeNibble(n);
        EXPECT(std::fabs(m.uu * un + m.uv * vn - c.u) < 1e-5f);
        EXPECT(std::fabs(m.vu * un + m.vv * vn - c.v) < 1e-5f);
    }

    // 9. Who has it: the PAL //e motherboard only. A ][ / ][+ on PAL timing
    //    ([B] Sather, Understanding the Apple II pp. 1-5, 8-14: no colour
    //    without a Eurocolor card) and the //c PAL ([E] owners' reports) keep
    //    the NTSC rules; NTSC machines are untouched.
    EXPECT(pom2::palenc::fittedTo(true, true));
    EXPECT(!pom2::palenc::fittedTo(true, false));
    EXPECT(!pom2::palenc::fittedTo(false, true));
    EXPECT(!pom2::palenc::fittedTo(false, false));
    {
        Memory machine;
        machine.setVideoStandard(VideoStandard::PAL);
        EXPECT(!Apple2Display::palEncoderFor(machine));   // a ][+ with 50 Hz timing
        machine.setIIEMode(true);
        EXPECT(Apple2Display::palEncoderFor(machine));    // a PAL //e
        machine.setVideoStandard(VideoStandard::NTSC);
        EXPECT(!Apple2Display::palEncoderFor(machine));
    }

    // 9b. A scratch display (the Paint / Text editors, the Page Inspector)
    //     renders an NTSC scratch Memory; on a PAL //e it is told the live
    //     machine's answer: setPalEncoderOverride, shaped like
    //     setFlashPhaseOverride.
    {
        Memory scratch;                                // NTSC, as the editors' is
        scratch.setIIEMode(true);
        scratch.memRead(0xC050);
        scratch.memRead(0xC057);
        for (int a = 0x2000; a < 0x4000; ++a)          // HGR orange: $AA / $D5
            scratch.memWrite(static_cast<std::uint16_t>(a), (a & 1) ? 0xD5 : 0xAA);
        Apple2Display d;
        d.setHiResMode(Apple2Display::HiResMode::ColorNTSC);
        auto mid = [&]() { return d.pixels()[100 * d.width() + d.width() / 2] | 0xFF000000u; };
        float m4[4];
        d.render(scratch);
        const std::uint32_t ntsc = mid();
        EXPECT(!d.palEncoderMatrix(m4));
        d.setPalEncoderOverride(1);
        d.render(scratch);
        EXPECT(d.palEncoderMatrix(m4));
        EXPECT(mid() == pom2::palenc::palette()[kOrange]);
        EXPECT(mid() != ntsc);
        d.setPalEncoderOverride(-1);                   // back to the Memory's own
        d.render(scratch);
        EXPECT(!d.palEncoderMatrix(m4) && mid() == ntsc);
        Memory palIIe;
        palIIe.setVideoStandard(VideoStandard::PAL);
        palIIe.setIIEMode(true);
        d.setPalEncoderOverride(0);                    // forced off on a PAL //e
        d.render(palIIe);
        EXPECT(!d.palEncoderMatrix(m4));
    }

    // 10. The switch locked inverted, with its chroma: the monitor's A.C.C.
    //     (BurstMonitor.h), through monitorLineChroma — TEXT thrown in HBL on
    //     every line from 16 lines above the picture to a given line, as the
    //     photographs were taken. With 1-state bursts to the bottom, the
    //     photographs' bars (orange, violet; through the monitor's RGB
    //     clipping) give a gain of 1.0-1.11 at visible line 14-18, 1.29-1.57
    //     at 51-54, 1.9-2.22 at 80-84 and ~2.2-2.3 from line 156 down; on
    //     full bursts the same bars are flat (gain 1).
    {
        using pom2::LineColour;
        auto at = [](int line, int hpos) {
            return static_cast<std::uint64_t>(line) * 65u + static_cast<std::uint64_t>(hpos);
        };
        auto picture = [&](int on, int off, int last) {
            std::vector<pom2::TextEdge> e;
            for (int y = 312 - 16; y < 312; ++y) e.push_back({at(y, on), true}), e.push_back({at(y, off), false});
            for (int y = 0; y <= last; ++y) e.push_back({at(y, on), true}), e.push_back({at(y, off), false});
            const auto f = pom2::computeColourBurst(false, e.data(), e.size(), 312, pom2::kBurstIIe);
            std::array<pom2::LineChroma, 192> codes{};
            std::array<LineColour, 192> d{};
            pom2::monitorLineChroma(f, VideoStandard::PAL, codes, &d);
            return d;
        };
        auto d = picture(3, 15, 191);            // 1 burst state to the bottom
        std::printf("A.C.C. after 1-state bursts: line 14 %.3f, 54 %.3f, 84 %.3f, 189 %.3f\n",
                    d[14].gain, d[54].gain, d[84].gain, d[189].gain);
        EXPECT(d[100].v < 0.0f);                  // still the inverted lock
        EXPECT(d[14].gain > 1.0f && d[14].gain < 1.3f);
        EXPECT(d[54].gain > 1.3f && d[54].gain < 1.7f);
        EXPECT(d[84].gain > 1.7f && d[84].gain < 2.3f);
        EXPECT(d[189].gain > 2.0f && d[189].gain < 2.4f);
        d = picture(1, 13, 191);                  // 3 states: colour, barely raised
        EXPECT(d[100].v > 0.0f && d[100].gain >= 1.0f && d[100].gain < 1.15f);
        // Full bursts after weak ones: the peak charges at once, so wherever
        // the photographs show normal colour again the gain is exactly 1 —
        // the 2-state run ending on line 151 and the 1-state runs ending on
        // 40 and 116 ([A] photographs of 2026-11-28).
        for (const auto& run : {std::array<int, 4>{2, 14, 151, 165},
                                // normal colour's half-rise is at +15.4 lines
                                // (photographs 14.9-16.1): full two lines on.
                                std::array<int, 4>{3, 15, 40, 58},
                                std::array<int, 4>{3, 15, 116, 134}}) {
            d = picture(run[0], run[1], run[2]);
            for (int y = run[3]; y < 192; ++y)
                EXPECT(d[static_cast<std::size_t>(y)].gain == 1.0f &&
                       d[static_cast<std::size_t>(y)].v == 1.0f);
        }
        // Text on lines 0-160 (161 burst-less lines), graphics below: no
        // over-saturation once colour is back (the killer's own return aside).
        const std::vector<pom2::TextEdge> textTop{{at(160, 30), false}};
        const auto f = pom2::computeColourBurst(true, textTop.data(), textTop.size(), 312,
                                                pom2::kBurstIIe);
        std::array<pom2::LineChroma, 192> codes{};
        monitorLineChroma(f, VideoStandard::PAL, codes, &d);
        for (int y = 161; y < 192; ++y) EXPECT(d[static_cast<std::size_t>(y)].gain <= 1.0f);
        // 161 burst-less lines — an odd number — leave the decoder out of
        // step: it finds the error, recharges (colour muted), toggles on
        // line 168 and is at full colour from 176.
        for (int y = 177; y < 192; ++y) EXPECT(d[static_cast<std::size_t>(y)].gain == 1.0f);
    }

    std::printf("pal_colour_encoder OK\n");
    return 0;
}
