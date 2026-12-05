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

// Sather's colour-burst mechanism through every colour pipeline
// (Apple2Display_Burst.cpp): TEXT active during horizontal blanking removes
// that line's colour burst (CLRGATE', ColourBurst.h); NTSC MIXED text keeps
// its chroma; PAL GR+2 cuts it. The stimulus is a 65-cycle 6502 loop of this
// test's own that throws TEXT on and off inside HBL on every line, so the
// burst window sees TEXT for a chosen number of states.
//   1. PAL, two burst states a line: the decoder's identification reads no
//      R-Y swing and its killer acts (LUT/AppleWin: the 1-bit dot stream;
//      OE: luminance only).
//   2. PAL, one burst state: the identification sets the decoder's switch
//      out of step, R-Y comes out negated.
//   3. The OE GPU mode hands such frames to its CPU twin, pixel-identical.
//   4. Monochrome is untouched (no burst on that wire).
//   5. NTSC, no burst on the visible lines: the AppleColor killer keeps
//      colour for a while, then drops it.
//   6. NTSC MIXED with "Sharp text" off: the four text rows keep chroma
//      (Sather IIe p. 8-16); PAL's do not (the LS175 latch).

#include "Apple2Display.h"
#include "BurstMonitor.h"
#include "M6502.h"
#include "Memory.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

using Mode = Apple2Display::HiResMode;

struct Rig {
    std::unique_ptr<Memory> mem = std::make_unique<Memory>();
    std::unique_ptr<M6502>  cpu;
    Rig() { cpu = std::make_unique<M6502>(mem.get()); mem->setCpu(cpu.get()); }
};

constexpr uint16_t kProg = 0x0300;

// TEXT on at hpos offHpos-4, off at offHpos, on every line from 20 lines
// before the picture to its end. `textInHbl` false: the same loop throws
// $C050 twice (no TEXT at all) — the control frame, same timing, same RAM.
//
// `overSync`: TEXT comes on two cycles earlier (hpos offHpos-6), so that with
// offHpos 13 it already stands when the line's sync samples GR+2 (hpos 7,
// ColourBurst.h kTrapClockHpos - kGrLagStates): the PAL //e's luminance trap
// is out on those lines.
void setupFrame(Rig& r, VideoStandard vstd, int offHpos, bool textInHbl, bool mixed,
                bool overSync = false)
{
    Memory& m = *r.mem;
    m.setIIEMode(true);
    m.setVideoStandard(vstd);
    for (int a = 0x2000; a < 0x4000; ++a)
        m.memWrite(static_cast<uint16_t>(a), ((a & 0x7F) < 20) ? ((a & 1) ? 0xAA : 0xD5)
                                                                : ((a & 1) ? 0xD5 : 0xAA));
    for (int a = 0x0400; a < 0x0800; ++a) m.memWrite(static_cast<uint16_t>(a), 0xC1);   // 'A'
    m.memRead(0xC050);
    m.memRead(0xC057);
    m.memRead(0xC054);
    m.memRead(mixed ? 0xC053 : 0xC052);

    const int lines = pom2VideoTiming(vstd).scanlinesPerFrame;
    const uint64_t frame = 65ull * static_cast<uint64_t>(lines);
    constexpr int kLead = 20;   // start in the blanking lines before line 0
    std::vector<uint8_t> p = {0xA2, static_cast<uint8_t>(kLead + 192)};   // LDX #n
    const uint16_t loop = static_cast<uint16_t>(kProg + p.size());
    const uint8_t on = textInHbl ? 0x51 : 0x50;
    p.insert(p.end(), {0x2C, on, 0xC0});                                  // BIT $C05x
    if (overSync) p.push_back(0xEA);                                      // NOP
    p.insert(p.end(), {0x2C, 0x50, 0xC0});                                // BIT $C050
    for (int i = 0; i < (overSync ? 25 : 26); ++i) p.push_back(0xEA);    // NOP: 65 cycles a line
    p.push_back(0xCA);                                                    // DEX
    p.push_back(0xD0);                                                    // BNE loop
    p.push_back(static_cast<uint8_t>(loop - (kProg + p.size() + 1)));
    const uint16_t spin = static_cast<uint16_t>(kProg + p.size());
    p.insert(p.end(), {0x4C, static_cast<uint8_t>(spin & 0xFF), static_cast<uint8_t>(spin >> 8)});
    for (size_t i = 0; i < p.size(); ++i) m.memWrite(static_cast<uint16_t>(kProg + i), p[i]);

    // BIT $C050 (the second access) lands on hpos offHpos: its instruction
    // starts 7 cycles earlier, the LDX 2 before that.
    const uint64_t start = frame - static_cast<uint64_t>(kLead) * 65 +
                           static_cast<uint64_t>(offHpos - 7 - 2 - (overSync ? 2 : 0));
    m.setCycleCounter(start);
    m.beginVideoEventFrame();
    r.cpu->setProgramCounter(kProg);
    while (m.getCycleCounter() < frame + 192ull * 65 + 40) r.cpu->step();
}

struct Shot {
    std::vector<uint32_t> px;
    int w = 0;
    std::array<uint8_t, 192> chroma{};
    bool routed = false;
};

// AppleWin's sub-mode for the shots that follow (its default is Tv).
Apple2Display::AppleWinSubMode gAwSub = Apple2Display::AppleWinSubMode::Tv;
// The PAL monitor (BurstMonitor.h PalMonitor) and the cross-colour amount for
// the shots that follow; a negative amount leaves the display's default.
int   gPalMonitor  = 0;
float gCrossColour = -1.0f;
// "Crisp MIXED text" (OeDemodParams::mixedTextSharp) for the shots that follow.
bool  gMixedSharp  = false;

Shot shoot(VideoStandard vstd, Mode mode, int offHpos, bool textInHbl, bool mixed = false,
           bool textSharp = true, bool overSync = false)
{
    Rig r;
    setupFrame(r, vstd, offHpos, textInHbl, mixed, overSync);
    Apple2Display d;
    d.setHiResMode(mode);
    d.setAppleWinSubMode(gAwSub);
    d.setPalMonitor(gPalMonitor);
    if (gCrossColour >= 0.0f) d.setCrossColour(gCrossColour);
    d.setAuxMemory(r.mem->auxData());
    Apple2Display::OeDemodParams p;
    p.textSharp = textSharp;
    p.mixedTextSharp = gMixedSharp;
    d.setOeDemodParams(p);
    d.render(*r.mem);
    Shot s;
    s.routed = d.mixedCompositeUsesFramebuffer();
    const uint32_t* px = d.pixels();
    s.w = d.width();
    s.px.assign(px, px + static_cast<size_t>(s.w) * 192);
    for (int y = 0; y < 192; ++y) s.chroma[static_cast<size_t>(y)] = d.lineChroma(y);
    return s;
}

void yuv(uint32_t px, float& y, float& u, float& v)
{
    const float r = float(px & 0xFF), g = float((px >> 8) & 0xFF), b = float((px >> 16) & 0xFF);
    y = 0.299f * r + 0.587f * g + 0.114f * b;
    u = 0.492f * (b - y);
    v = 0.877f * (r - y);
}

int spread(uint32_t px)
{
    const int r = px & 0xFF, g = (px >> 8) & 0xFF, b = (px >> 16) & 0xFF;
    return std::max({r, g, b}) - std::min({r, g, b});
}

int maxSpread(const Shot& s, int y0, int y1)
{
    int m = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = 0; x < s.w; ++x) m = std::max(m, spread(s.px[size_t(y) * s.w + x]));
    return m;
}

// Every strongly coloured pixel of `ctl`'s row has the opposite V in `inv`.
void assertVInverted(const Shot& ctl, const Shot& inv, int y, const char* what)
{
    // A frame the burst touched is in the 560 domain; the control may be 280.
    int checked = 0;
    for (int x = 0; x < inv.w; ++x) {
        float cy, cu, cv, iy, iu, iv;
        yuv(ctl.px[size_t(y) * ctl.w + size_t(x) * ctl.w / inv.w], cy, cu, cv);
        yuv(inv.px[size_t(y) * inv.w + x], iy, iu, iv);
        if (std::fabs(cv) < 30.0f) continue;
        assert(cv * iv < 0.0f && "R-Y inverted");
        ++checked;
    }
    assert(checked > 0);
    std::printf("  ok: %s — V inverted on %d pixels of line %d\n", what, checked, y);
}

// Mean chroma (|U,V| on the 8-bit scale) of a line's coloured pixels.
float meanChroma(const Shot& s, int y)
{
    float sum = 0.0f;
    int n = 0;
    for (int x = 0; x < s.w; ++x) {
        float py, pu, pv;
        yuv(s.px[size_t(y) * s.w + x], py, pu, pv);
        const float c = std::hypot(pu, pv);
        if (c < 20.0f) continue;
        sum += c;
        ++n;
    }
    return n ? sum / static_cast<float>(n) : 0.0f;
}

// The swing of a line's luminance at fs/4 (the dot pattern's own frequency,
// four dots a cycle in the 560 domain), white = 1.
double stripeSwing(const Shot& s, int y)
{
    double c = 0.0, q = 0.0;
    for (int x = 0; x < s.w; ++x) {
        float py, pu, pv;
        yuv(s.px[size_t(y) * s.w + x], py, pu, pv);
        const double th = 1.5707963267948966 * x;
        c += py / 255.0 * std::cos(th);
        q += py / 255.0 * std::sin(th);
    }
    return 2.0 * std::hypot(c, q) / s.w;
}

// The stripes of a trap-out line have ONE contrast in every pipeline
// (BurstMonitor.h kTrapOutStripeContrast). AppleWin's Monitor and Idealized
// sub-modes already keep part of fs/4 in their own luminance on every line:
// the stripes added there are only the rest (Apple2Display_Burst.cpp
// kAwMonitorKeep / kAwIdealizedKeep), two dots late like that luminance. Added whole and in the
// dot stream's place, the two patterns mostly cancelled (0.13 for 0.39).
void testAppleWinSubModeStripes()
{
    const auto pal = VideoStandard::PAL;
    using Sub = Apple2Display::AppleWinSubMode;
    const double oe = stripeSwing(shoot(pal, Mode::ColorCompositeOECpu, 13, true, false, true, true), 100);
    assert(oe > 0.02 && "the OE demod's trap-out line carries the stripes");
    for (Sub sub : {Sub::Tv, Sub::Monitor, Sub::Idealized}) {
        gAwSub = sub;
        const double own = stripeSwing(shoot(pal, Mode::ColorAppleWin, 14, false), 100);
        const double out = stripeSwing(shoot(pal, Mode::ColorAppleWin, 13, true, false, true, true), 100);
        std::printf("  AppleWin sub-mode %d: fs/4 swing %.3f untouched, %.3f trap out (OE demod %.3f)\n",
                    int(sub), own, out, oe);
        // 0.7-1.2: whole and in the dot stream's place Monitor gave 0.33 of the OE
        // demod's swing; measured 0.79-0.84 (the RGB clamp of AppleWin's more
        // saturated colours eats the rest).
        assert(out > 0.7 * oe && out < 1.2 * oe && "one stripe contrast in every pipeline");
    }
    gAwSub = Sub::Tv;
    std::printf("  ok: AppleWin Tv / Monitor / Idealized draw the stripes at the OE demod's contrast\n");
}

void testPal()
{
    const auto pal = VideoStandard::PAL;
    for (Mode mode : {Mode::ColorNTSC, Mode::ColorCompositeOECpu, Mode::ColorAppleWin}) {
        const char* name = Apple2Display::hiResModeName(mode);
        const Shot ctl  = shoot(pal, mode, 14, false);
        const Shot one  = shoot(pal, mode, 14, true);
        const Shot none = shoot(pal, mode, 15, true);
        for (int y = 0; y < 192; ++y) assert(ctl.chroma[size_t(y)] == 0);
        assert(maxSpread(ctl, 40, 41) > 60 && "control frame is in colour");
        for (int y = 24; y < 192; ++y) {   // the decoder settles above line 20
            assert(one.chroma[size_t(y)] == 1 && "two burst states: killed");
            assert(none.chroma[size_t(y)] == 2 && "one burst state: V inverted");
        }
        assert(maxSpread(one, 24, 192) <= 2 && "killed lines carry no chroma");
        std::printf("  ok: PAL %s — two burst states, no colour\n", name);
        assertVInverted(ctl, none, 100, name);
        // The monitor's A.C.C. (BurstMonitor.h): one-state bursts from above
        // the picture let its held peak leak, and the gain reaching the
        // pixels near the bottom is ~2 (x1.95 after the RGB clamp on these
        // orange/blue lines in the PAL //e's colours at saturation 0.75,
        // x1.28 in AppleWin's
        // more saturated NTSC ones) where the full-burst control has 1.
        const float c0 = meanChroma(ctl, 180), c1 = meanChroma(none, 180);
        std::printf("  ok: PAL %s — A.C.C. chroma x%.2f at line 180\n", name,
                    c0 > 0.0f ? c1 / c0 : 0.0f);
        assert(c0 > 0.0f && c1 > 1.2f * c0 && "the A.C.C. gain reaches the pixels");

        // A TEXT period that covers the sync and ends on hpos 13 leaves a
        // 3-state burst — normal colour — and the Apple's luminance trap out:
        // the dot pattern stays in the luminance of a line that keeps its
        // colour. [A] photographs of 2026-12-04: such bars are 16-29 %
        // brighter in encoded values (BurstMonitor.h kTrapOutStripeContrast).
        // Every colour pipeline draws the stripes (the LUT/MAME and AppleWin
        // ones kept a flat colour there until 2026-12-04): as a gamma-2.2
        // screen averages them, line 100 is brighter than the control's.
        const Shot three = shoot(pal, mode, 13, true, false, true, true);
        for (int y = 24; y < 192; ++y) assert(three.chroma[size_t(y)] == 0 && "3 states: colour");
        auto light = [](const Shot& s, int y) {      // mean linear light of a line
            double sum = 0.0;
            for (int x = 0; x < s.w; ++x) {
                float py, pu, pv;
                yuv(s.px[size_t(y) * s.w + x], py, pu, pv);
                sum += std::pow(double(py) / 255.0, 2.2);
            }
            return sum / s.w;
        };
        const double l0 = light(ctl, 100), l1 = light(three, 100);
        const double encoded = std::pow(l1 / l0, 1.0 / 2.2);
        std::printf("  ok: PAL %s — trap out, colour kept: line 100 x%.2f brighter (photos 1.16-1.28)\n",
                    name, encoded);
        assert(three.w == 560 && "the stripes need the 560 domain");
        // x1.15 in the PAL //e's colours (LUT and OE alike), x1.05 in
        // AppleWin's more saturated NTSC ones, whose stripes clip sooner
        // (the run's figures, 2026-12-05, kMonitorSaturation 0.75).
        assert(encoded > 1.03 && encoded < 1.35 && "the stripes brighten the line");
    }

    // OE GPU: the shader cannot vary per line; the frame goes to the CPU twin.
    const Shot gpuCtl = shoot(pal, Mode::ColorCompositeOE, 14, false);
    const Shot gpu    = shoot(pal, Mode::ColorCompositeOE, 15, true);
    const Shot cpu    = shoot(pal, Mode::ColorCompositeOECpu, 15, true);
    assert(!gpuCtl.routed && gpu.routed);
    assert(gpu.px == cpu.px && "routed GPU frame = OE CPU frame");
    std::printf("  ok: PAL OE GPU routes burst-less lines to its CPU twin\n");

    // Monochrome: nothing changes.
    const Shot monoCtl = shoot(pal, Mode::MonoWhite, 15, false);
    const Shot mono    = shoot(pal, Mode::MonoWhite, 15, true);
    assert(monoCtl.px == mono.px);
    for (int y = 0; y < 192; ++y) assert(mono.chroma[size_t(y)] == 0);
    std::printf("  ok: monochrome untouched\n");
}

// ── Frames set up by hand (no program): one soft-switch read at a beam
// position. The cases a bug hunt found on 2026-12-05.
// For the hand frames that follow: the text page's fill byte, and the OE
// demod's own delay line ("PAL composite").
int  gTextByte = 0xC1;
bool gPalMode  = false;
// PAGE2 on at the frame's start; text page 2 ($0800) is then filled with spaces,
// so a band drawn from it shows no lit cell.
bool gStartPage2 = false;

struct Hand {
    std::vector<uint32_t> px;
    int w = 0;
    std::array<uint8_t, 192> chroma{};
};
// `startText` / `startMixed`: the switches at the frame's start; then `sw` is
// read at line `line`, hpos `hpos`.
Hand handFrame(Mode mode, VideoStandard vs, bool startText, bool startMixed, uint16_t sw,
               int line, int hpos, bool textSharp = true, bool card = true)
{
    (void)card;
    auto mem = std::make_unique<Memory>();
    Memory& m = *mem;
    m.setIIEMode(true);
    m.setVideoStandard(vs);
    for (int a = 0x2000; a < 0x4000; ++a) m.memWrite(uint16_t(a), (a & 1) ? 0xD5 : 0xAA);
    for (int a = 0x0400; a < 0x0800; ++a) m.memWrite(uint16_t(a), static_cast<uint8_t>(gTextByte));
    for (int a = 0x0800; a < 0x0C00; ++a) m.memWrite(uint16_t(a), 0xA0);
    m.memRead(startText ? 0xC051 : 0xC050);
    m.memRead(0xC057);
    m.memRead(gStartPage2 ? 0xC055 : 0xC054);
    m.memRead(startMixed ? 0xC053 : 0xC052);
    const uint64_t frame = 65ull * static_cast<uint64_t>(pom2VideoTiming(vs).scanlinesPerFrame);
    m.setCycleCounter(frame);
    m.beginVideoEventFrame();
    m.setCycleCounter(frame + static_cast<uint64_t>(line) * 65 + static_cast<uint64_t>(hpos));
    m.memRead(sw);
    m.setCycleCounter(frame + 200ull * 65);
    Apple2Display d;
    d.setHiResMode(mode);
    d.setAppleWinSubMode(gAwSub);
    d.setAuxMemory(m.auxData());
    Apple2Display::OeDemodParams p;
    p.textSharp = textSharp;
    p.palMode   = gPalMode;
    d.setOeDemodParams(p);
    d.render(m);
    d.demodCompositeForCapture();
    Hand h;
    const uint32_t* px = d.pixels();
    h.w = d.width();
    h.px.assign(px, px + static_cast<size_t>(h.w) * 192);
    for (int y = 0; y < 192; ++y) h.chroma[static_cast<size_t>(y)] = d.lineChroma(y);
    return h;
}
int handSpread(const Hand& h, int y0, int y1, int c0 = 0, int c1 = 40)
{
    int worst = 0;
    const int per = h.w / 40;
    for (int y = y0; y < y1; ++y)
        for (int x = c0 * per; x < c1 * per; ++x) {
            const uint32_t p = h.px[static_cast<size_t>(y) * h.w + x];
            const int r = p & 0xFF, g = (p >> 8) & 0xFF, b = (p >> 16) & 0xFF;
            worst = std::max(worst, std::max({r, g, b}) - std::min({r, g, b}));
        }
    return worst;
}
int handLit(const Hand& h, int y, int c0, int c1)
{
    int n = 0;
    const int per = h.w / 40;
    for (int x = c0 * per; x < c1 * per; ++x) {
        const uint32_t p = h.px[static_cast<size_t>(y) * h.w + x];
        if (int(p & 0xFF) + int((p >> 8) & 0xFF) + int((p >> 16) & 0xFF) > 300) ++n;
    }
    return n;
}

void testTextDotsEveryPipeline()
{
    const auto pal = VideoStandard::PAL, ntsc = VideoStandard::NTSC;
    // TEXT above a graphics picture ($C050 at line 150, in HBL): text lines
    // carry no chroma out of a PAL //e, and none on an NTSC line the killer
    // has cut. AppleWin demodulates every row and kept its fringes there.
    for (Mode mode : {Mode::ColorNTSC, Mode::ColorCompositeOECpu, Mode::ColorCompositeOE,
                      Mode::ColorAppleWin, Mode::ChatMauveRGB}) {
        const Hand h = handFrame(mode, pal, true, false, 0xC050, 150, 2);
        assert(handSpread(h, 0, 150) <= 2 && "PAL: text lines carry no chroma");
        assert(handLit(h, 60, 0, 40) > 20 && "and the text is still there");
        // The RGB mode with no card is the composite wire: it has a burst, so
        // the first graphics lines under the text are grey like ColorNTSC's.
        assert(h.chroma[150] == 1 && handSpread(h, 150, 152) <= 2 && "killed under the text");
        assert(handSpread(h, 185, 192) > 60 && "colour is back lower down");
    }
    for (Mode mode : {Mode::ColorCompositeOECpu, Mode::ColorAppleWin}) {
        const Hand h = handFrame(mode, ntsc, true, false, 0xC050, 150, 2);
        int killed = -1;
        for (int y = 0; y < 150 && killed < 0; ++y) if (h.chroma[size_t(y)] == 1) killed = y;
        assert(killed >= 0 && handSpread(h, killed, 150) <= 2 && "NTSC: killed text lines are grey");
    }
    std::printf("  ok: text lines above a picture carry no chroma (PAL), nor killed ones (NTSC)\n");

    // MIXED changed in the middle of a line of the band: the text half of
    // that line is the crisp patched text. AppleWin repainted it from the
    // dot stream, where the band is black.
    for (Mode mode : {Mode::ColorNTSC, Mode::ColorCompositeOECpu, Mode::ColorCompositeOE,
                      Mode::ColorAppleWin}) {
        const Hand on = handFrame(mode, pal, false, false, 0xC053, 165, 45);
        assert(handLit(on, 165, 25, 40) > 10 && "MIXED on mid-line: the text half is drawn");
        const Hand off = handFrame(mode, pal, false, true, 0xC052, 170, 45);
        assert(handLit(off, 170, 0, 16) > 10 && "MIXED off mid-line: the text half is drawn");
    }
    std::printf("  ok: a MIXED change mid-line keeps its text half in every pipeline\n");

    // OE GPU and its CPU twin, a frame with a MIXED band that ends in TEXT,
    // Sharp text on: the same picture.
    {
        const Hand g = handFrame(Mode::ColorCompositeOE, pal, false, true, 0xC051, 190, 18);
        const Hand c = handFrame(Mode::ColorCompositeOECpu, pal, false, true, 0xC051, 190, 18);
        assert(g.w == c.w && g.px == c.px && "OE GPU = OE CPU on a band frame ending in TEXT");
        std::printf("  ok: OE GPU and CPU agree on a MIXED-band frame that ends in TEXT\n");
    }

    // A band row that is graphics again (MIXED cleared at line 170): its sync
    // saw MIXED text, the trap is out, the stripes are drawn — under the OE
    // pipelines too, whose demod stops above the band.
    for (Mode mode : {Mode::ColorCompositeOECpu, Mode::ColorCompositeOE, Mode::ColorAppleWin}) {
        const Hand ctl = handFrame(mode, pal, false, false, 0xC054, 100, 2);     // nothing changes
        const Hand off = handFrame(mode, pal, false, true, 0xC052, 170, 45);
        int diff = 0;
        const int per = off.w / 40;
        if (ctl.w == off.w)
            for (int x = 20 * per; x < 40 * per; ++x)
                if (ctl.px[size_t(170) * ctl.w + x] != off.px[size_t(170) * off.w + x]) ++diff;
        std::printf("    %s: line 170 graphics columns, %d pixels carry the stripes\n",
                    Apple2Display::hiResModeName(mode), diff);
        assert(diff > 200 && "a band-split graphics row gets the burst treatment");
    }
    std::printf("  ok: a band row turned graphics again is treated in every pipeline\n");

    // ...and at ONE contrast: those rows are the LUT painter's under AppleWin
    // too, so its Monitor sub-mode must not scale and lag the stripes there
    // as on the rows its own filter painted (a third of the contrast).
    {
        auto swing = [](const Hand& h, int y, int c0, int c1) {
            double c = 0.0, q = 0.0;
            const int per = h.w / 40;
            for (int x = c0 * per; x < c1 * per; ++x) {
                float py, pu, pv;
                yuv(h.px[size_t(y) * h.w + x], py, pu, pv);
                c += py / 255.0 * std::cos(1.5707963267948966 * x);
                q += py / 255.0 * std::sin(1.5707963267948966 * x);
            }
            return 2.0 * std::hypot(c, q) / ((c1 - c0) * per);
        };
        const double lut = swing(handFrame(Mode::ColorNTSC, pal, false, true, 0xC052, 170, 45), 170, 22, 40);
        gAwSub = Apple2Display::AppleWinSubMode::Monitor;
        const double aw = swing(handFrame(Mode::ColorAppleWin, pal, false, true, 0xC052, 170, 45), 170, 22, 40);
        gAwSub = Apple2Display::AppleWinSubMode::Tv;
        std::printf("    band row 170: fs/4 swing %.3f LUT, %.3f AppleWin Monitor\n", lut, aw);
        assert(lut > 0.05 && aw > 0.8 * lut && aw < 1.25 * lut);
    }

    // OE GPU, Sharp text OFF, a MIXED-band frame that ends in TEXT: the band's
    // text is there, as in its CPU twin (it was black: the gate named the
    // CPU mode's flag).
    {
        const Hand g = handFrame(Mode::ColorCompositeOE, pal, false, true, 0xC051, 176, 2, false);
        const Hand c = handFrame(Mode::ColorCompositeOECpu, pal, false, true, 0xC051, 176, 2, false);
        assert(handLit(c, 163, 0, 40) > 20 && handLit(g, 163, 0, 40) > 20 &&
               "the MIXED band's text shows in OE GPU with Sharp text off");
        std::printf("  ok: OE GPU keeps the MIXED band's text with Sharp text off\n");
    }

    // The OE demod's delay line on: a whole TEXT line sends no chroma into
    // the graphics line under it (the latch cut it at the Apple). Whatever
    // the text says, that line is the same pixels.
    {
        gPalMode = true;
        gTextByte = 0xC1;
        const Hand a = handFrame(Mode::ColorCompositeOECpu, pal, true, false, 0xC050, 83, 2);
        gTextByte = 0x2A;
        const Hand b = handFrame(Mode::ColorCompositeOECpu, pal, true, false, 0xC050, 83, 2);
        gTextByte = 0xC1;
        gPalMode = false;
        assert(a.w == b.w);
        {   // the premise: the two text pages do draw different text rows
            bool differ = false;
            for (int x = 0; x < a.w && !differ; ++x)
                for (int y = 40; y < 48 && !differ; ++y)
                    differ = a.px[size_t(y) * a.w + x] != b.px[size_t(y) * b.w + x];
            assert(differ && "the two frames differ where the text is");
        }
        for (int y = 83; y < 100; ++y)
            for (int x = 0; x < a.w; ++x)
                assert(a.px[size_t(y) * a.w + x] == b.px[size_t(y) * b.w + x] &&
                       "text above does not colour the graphics line under it");
        std::printf("  ok: OE delay line — a text line leaks no chroma into the line below\n");
    }
}

// The two monitor settings reach the picture (they were pinned as getters and
// setters only): the cross-colour amount scales the coloured texture of a
// trap-out line, and the Philips monitor answers a burst the JVC does not.
// One PAGE2 throw in vertical blanking, MIXED on, PAGE2 on at the frame's
// start: with no beam-time RAM the one-way flip shows page 1 on the whole
// picture, band included — in every pipeline. The composite ones drew their
// band from page 2 (render()'s state leaves blanking throws out) under
// graphics rows from page 1 (DISPLAY-016, a differential fuzz, 2026-12-05).
void testBandPageAfterBlankingFlip()
{
    const auto pal = VideoStandard::PAL;
    gStartPage2 = true;
    for (Mode mode : {Mode::MonoWhite, Mode::ColorNTSC, Mode::ColorCompositeOECpu,
                      Mode::ColorCompositeOE, Mode::ColorAppleWin}) {
        const Hand h = handFrame(mode, pal, false, true, 0xC054, 235, 4);
        const int lit = handLit(h, 170, 0, 40);
        std::printf("    %s: %d lit pixels on band row 170\n", Apple2Display::hiResModeName(mode), lit);
        assert(lit > 20 && "the band is text page 1's, as the graphics rows are page 1's");
    }
    // The control: thrown in the picture, the same flip already agreed.
    for (Mode mode : {Mode::MonoWhite, Mode::ColorCompositeOECpu, Mode::ColorAppleWin}) {
        const Hand h = handFrame(mode, pal, false, true, 0xC054, 100, 4);
        assert(handLit(h, 170, 0, 40) > 20);
    }
    gStartPage2 = false;
    std::printf("  ok: a page flip in vertical blanking gives one band page in every pipeline\n");
}

void testMonitorSettingsReachThePicture()
{
    const auto pal = VideoStandard::PAL;
    for (Mode mode : {Mode::ColorNTSC, Mode::ColorCompositeOECpu, Mode::ColorAppleWin}) {
        // Chroma that changes ALONG a line of one colour: the texture.
        auto texture = [](const Shot& s, int y) {
            double sum = 0.0;
            float pu0 = 0.0f, pv0 = 0.0f;
            for (int x = 0; x < s.w; ++x) {
                float py, pu, pv;
                yuv(s.px[size_t(y) * s.w + x], py, pu, pv);
                if (x > 0) sum += std::fabs(pu - pu0) + std::fabs(pv - pv0);
                pu0 = pu; pv0 = pv;
            }
            return sum / s.w;
        };
        gCrossColour = 0.0f;
        const double t0 = texture(shoot(pal, mode, 13, true, false, true, true), 100);
        gCrossColour = 0.5f;
        const double t5 = texture(shoot(pal, mode, 13, true, false, true, true), 100);
        gCrossColour = 1.0f;
        const double t1 = texture(shoot(pal, mode, 13, true, false, true, true), 100);
        gCrossColour = -1.0f;
        std::printf("    %s: chroma texture of a trap-out line %.2f / %.2f / %.2f at cross-colour 0 / 0.5 / 1\n",
                    Apple2Display::hiResModeName(mode), t0, t5, t1);
        if (mode == Mode::ColorAppleWin) {
            // AppleWin's own artifact texture is three times the cross-colour's
            // and not in step with it: the amount moves the picture, not in
            // one direction (39.4 / 38.8 / 44.6 when this was written).
            assert(std::fabs(t1 - t0) > 1.0 && "the amount reaches the picture");
        } else {
            assert(t5 > t0 + 2.0 && t1 > t5 + 2.0 && "the amount reaches the picture, and more is more");
        }
    }
    // One-state bursts on every line: the JVC locks inverted and keeps the
    // colour; the Philips model's whole-frame rules answer otherwise.
    gPalMonitor = 0;
    const Shot jvc = shoot(pal, Mode::ColorNTSC, 15, true);
    gPalMonitor = 1;
    const Shot philips = shoot(pal, Mode::ColorNTSC, 15, true);
    gPalMonitor = 0;
    int differ = 0;
    for (int y = 24; y < 192; ++y) differ += jvc.chroma[size_t(y)] != philips.chroma[size_t(y)];
    std::printf("    JVC against Philips on 1-state bursts: %d lines answered differently\n", differ);
    assert((differ > 0 || jvc.px != philips.px) && "the monitor choice reaches the picture");
    std::printf("  ok: the PAL monitor and the cross-colour amount reach the picture\n");
}

void testNtsc()
{
    const auto ntsc = VideoStandard::NTSC;
    const Shot s = shoot(ntsc, Mode::ColorNTSC, 16, true);
    assert(s.chroma[10] == 0 && "the killer holds colour for a while");
    assert(s.chroma[191] == 1 && "then drops it");
    int first = -1;
    for (int y = 0; y < 192 && first < 0; ++y) if (s.chroma[size_t(y)]) first = y;
    std::printf("  ok: NTSC burst-less picture, colour off from line %d\n", first);

    // MIXED: the text rows' chroma.
    const Shot ntscBand  = shoot(ntsc, Mode::ColorCompositeOECpu, 14, false, true, false);
    const Shot ntscSharp = shoot(ntsc, Mode::ColorCompositeOECpu, 14, false, true, true);
    const Shot palBand   = shoot(VideoStandard::PAL, Mode::ColorCompositeOECpu, 14, false, true, false);
    assert(maxSpread(ntscBand, 160, 192) > 40 && "NTSC MIXED text keeps colour fringes");
    // Sharp text is about full-screen TEXT: it no longer keeps the band crisp
    // (it did until 2026-12-05, and it is the default).
    assert(maxSpread(ntscSharp, 160, 192) > 40 && "NTSC MIXED text keeps its fringes with Sharp text on too");
    assert(maxSpread(palBand, 160, 192) == 0 && "PAL MIXED text: chroma cut");
    const Shot ntscGpu = shoot(ntsc, Mode::ColorCompositeOE, 14, false, true, false);
    assert(!ntscGpu.routed && "a 40-column band demodulates on the GPU");
    // The user's option: crisp, colourless MIXED text under the NTSC rules
    // too — not the NTSC machine's picture, a readability choice.
    gMixedSharp = true;
    for (Mode mode : {Mode::ColorCompositeOECpu, Mode::ColorCompositeOE, Mode::ColorAppleWin}) {
        const Shot crisp = shoot(ntsc, mode, 14, false, true, true);
        assert(maxSpread(crisp, 160, 192) == 0 && "Crisp MIXED text: no chroma in the band");
        int lit = 0;
        for (int x = 0; x < crisp.w; ++x)
            if ((crisp.px[size_t(165) * crisp.w + x] & 0x00FFFFFFu) != 0) ++lit;
        assert(lit > 10 && "and the text is there");
    }
    gMixedSharp = false;
    std::printf("  ok: MIXED band — NTSC coloured (Sharp text on or off), PAL not; "
                "\"Crisp MIXED text\" makes it colourless\n");
}

} // namespace

int main()
{
    std::printf("colour_burst_pipelines:\n");
    testPal();
    testAppleWinSubModeStripes();
    testTextDotsEveryPipeline();
    testBandPageAfterBlankingFlip();
    testMonitorSettingsReachThePicture();
    testNtsc();
    std::printf("colour_burst_pipelines OK\n");
    return 0;
}
