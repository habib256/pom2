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

// Horizontal (mid-scanline, per-byte-column) beam-racing for the 560-wide IIe
// modes. horizontal_split_smoke pins the legacy 280-wide path; this pins the
// 560-dot path in BOTH outputs:
//   1. the RGBA frame80 (renderInternalSegment's save/restore window), and
//   2. the composite signal (paintText80/paintDhgr now column-bounded).
// A IIe frame whose lower band re-flips $C050/$C051 every scanline — graphics
// (DHGR) from byte column 0, 80-column TEXT from byte column 20 — must paint,
// ON THE SAME LINE, the DHGR image/waveform in the left 280 dots and the
// 80-col text in the right 280 dots of the 560-wide output.
//
// Plan: TODO.md [Display] "Split horizontal mid-scanline", 560-wide increment.

#include "Apple2Display.h"
#include "LeChatMauveCard.h"
#include "Memory.h"
#include "ScreenLead.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

constexpr uint16_t SET_TEXT     = 0xC051;
constexpr uint16_t CLR_TEXT     = 0xC050;
constexpr uint16_t SET_HIRES    = 0xC057;
constexpr uint16_t IIE_80COL_ON = 0xC00D;
constexpr uint16_t DHIRES_ON    = 0xC05E;

constexpr int W         = 560;
// The 80COL split: hpos 45 → col 21 (`hpos - 24`, with PAGE2) since
// 2026-11-08. [A] Logic analyser on a real PAL //e rev B (Accurapple
// logic_ana/ls166.csv @ 69f45f3): the first aux load after a mid-line STA
// $C00D belongs to the byte a PAGE2 flip reaches (raster_switch_kind_offset).
// Re-anchored 2026-11-08 with the $C019 one-cycle lead (arekkusu42 BEAMPOS; Apple2Display_Beam.cpp beamColForEvent): every switch kind moved one column right.
constexpr int kSplitDot = 21 * 14;     // 294
// The TEXT split at the same hpos lands on col 22: one column right of PAGE2 — AppleWin GH#656 / MAME PR #15247 photos
// (Apple2Display_Beam.cpp beamColForEvent).
constexpr int kTextSplitDot = 22 * 14; // 308
constexpr int kBandTop  = 96;          // row-aligned (12 * 8)

// Fill main + aux text page ($0400-$07FF) and HGR page ($2000-$3FFF) with
// deterministic per-address data; filling every byte makes the exact text/HGR
// interleave the renderer uses irrelevant.
void populate(Memory& mem)
{
    uint8_t* aux = mem.auxDataMutable();
    for (uint32_t a = 0x0400; a < 0x0800; ++a) {
        mem.memWrite(static_cast<uint16_t>(a), static_cast<uint8_t>(0xA0 + (a & 0x3F)));
        aux[a] = static_cast<uint8_t>(0xA0 + ((a * 3) & 0x3F));
    }
    for (uint32_t a = 0x2000; a < 0x4000; ++a) {
        mem.memWrite(static_cast<uint16_t>(a), static_cast<uint8_t>(a & 0x7F));
        aux[a] = static_cast<uint8_t>((a * 5) & 0x7F);
    }
}

// IIe + 80COL + DHIRES + HIRES latched; caller picks graphics/text via $C050/1.
void setup560(Memory& mem)
{
    mem.setIIEMode(true);
    populate(mem);
    mem.memWrite(IIE_80COL_ON, 0);
    mem.memRead(DHIRES_ON);
    mem.memRead(SET_HIRES);
}

// Fresh full-screen DHGR / full-screen 80-col text / beam-raced (DHGR top,
// per-scanline DHGR|text strip in the lower band) Memory objects. Rebuilt per
// section because rendering consumes the video-event log.
void makeDhgr(Memory& m) { setup560(m); m.memRead(CLR_TEXT); }
void makeText(Memory& m) { setup560(m); m.memRead(SET_TEXT); }
void makeBeam(Memory& m)
{
    setup560(m);
    m.memRead(CLR_TEXT);                  // frame-start = DHGR
    m.setCycleCounter(0);
    m.beginVideoEventFrame();
    for (int y = kBandTop; y < 192; ++y) {
        m.setCycleCounter(static_cast<uint64_t>(y) * 65 + 5);   // HBL → col 0
        m.memRead(CLR_TEXT);              // DHGR from column 0
        m.setCycleCounter(static_cast<uint64_t>(y) * 65 + 45);  // hpos 45 → TEXT from col 22 (`hpos - 23`)
        m.memRead(SET_TEXT);              // 80-col text from column 20
    }
}

template <typename T>
bool spanEqual(const std::vector<T>& a, const std::vector<T>& b, int y, int x0, int x1)
{
    return std::memcmp(a.data() + static_cast<size_t>(y) * W + x0,
                       b.data() + static_cast<size_t>(y) * W + x0,
                       static_cast<size_t>(x1 - x0) * sizeof(T)) == 0;
}

// RGBA frame80 (560-wide) in ColorNTSC — the LUT render path, consistent for
// both graphics and text end-states (ColorCompositeOECpu would demodulate
// graphics frames into frame80 instead, a different buffer).
std::vector<uint32_t> frameOf(Memory& mem)
{
    Apple2Display d;
    d.setAuxMemory(mem.auxDataMutable());
    d.render(mem);
    assert(d.width() == W);
    const uint32_t* p = d.pixels();
    return std::vector<uint32_t>(p, p + static_cast<size_t>(W) * d.height());
}

// Composite signal (560-wide) in ColorCompositeOECpu.
std::vector<uint8_t> signalOf(Memory& mem)
{
    Apple2Display d;
    d.setAuxMemory(mem.auxDataMutable());
    d.setHiResMode(Apple2Display::HiResMode::ColorCompositeOECpu);
    d.render(mem);
    assert(d.signalProduced());
    const uint8_t* s = d.signal();
    return std::vector<uint8_t>(s, s + static_cast<size_t>(d.signalWidth()) * d.signalHeight());
}

template <typename T>
void checkSplit(const std::vector<T>& dhgr, const std::vector<T>& text,
                const std::vector<T>& beam, const char* what)
{
    // Sanity: the two images/waveforms differ in both windows.
    for (int y : {100, 150}) {
        assert(!spanEqual(dhgr, text, y, 0, kTextSplitDot));
        assert(!spanEqual(dhgr, text, y, kTextSplitDot, W));
    }
    // Top band: full-width DHGR.
    for (int y : {8, 40, 88})
        assert(spanEqual(beam, dhgr, y, 0, W) && what);
    // Split band: left DHGR, right 80-col text — same line.
    for (int y : {kBandTop, 104, 150, 191}) {
        assert(spanEqual(beam, dhgr, y, 0, kTextSplitDot) && what);
        assert(spanEqual(beam, text, y, kTextSplitDot, W) && what);
        assert(!spanEqual(beam, text, y, 0, kTextSplitDot) && what);
        assert(!spanEqual(beam, dhgr, y, kTextSplitDot, W) && what);
    }
}

} // namespace

int main()
{
    // ── 1. RGBA frame80 (ColorNTSC LUT path). ────────────────────────────
    {
        Memory dh, tx, bm;
        makeDhgr(dh); makeText(tx); makeBeam(bm);
        checkSplit(frameOf(dh), frameOf(tx), frameOf(bm),
                   "frame80 560-wide split (DHGR left / 80-col text right)");
    }

    // ── 2. Composite signal (ColorCompositeOECpu). ───────────────────────
    {
        Memory dh, tx, bm;
        makeDhgr(dh); makeText(tx); makeBeam(bm);
        checkSplit(signalOf(dh), signalOf(tx), signalOf(bm),
                   "composite signal 560-wide split (DHGR left / 80-col text right)");
    }

    // ── 3. DISPLAY-005: 40-column text left, 80-column text right on the
    //       SAME line. The frame lives in frame80; the 40-column cells were
    //       painted into the 280-wide buffer and never doubled across, so
    //       they showed the previous frame (black on a fresh display).
    {
        auto any = [](Memory& mem, int& w) {
            Apple2Display d;
            d.setAuxMemory(mem.auxDataMutable());
            d.render(mem);
            w = d.width();
            const uint32_t* p = d.pixels();
            return std::vector<uint32_t>(p, p + static_cast<size_t>(w) * d.height());
        };
        auto base = [](Memory& m) {
            m.setIIEMode(true); populate(m); m.memRead(SET_TEXT);
            m.memWrite(0xC00C, 0);                       // 40 columns
        };
        Memory t40, t80, mix;
        base(t40);
        base(t80); t80.memWrite(IIE_80COL_ON, 0);
        base(mix);
        mix.setCycleCounter(0);
        mix.beginVideoEventFrame();
        for (int y = kBandTop; y < 192; ++y) {
            mix.setCycleCounter(static_cast<uint64_t>(y) * 65 + 5);
            mix.memWrite(0xC00C, 0);                     // 40 columns from column 0
            mix.setCycleCounter(static_cast<uint64_t>(y) * 65 + 45);
            mix.memWrite(IIE_80COL_ON, 0);               // 80 columns from column 21
        }
        int w40 = 0, w80 = 0, wm = 0;
        const auto a40 = any(t40, w40), a80 = any(t80, w80), am = any(mix, wm);
        assert(w40 == 280 && w80 == W && wm == W);
        for (int y = kBandTop; y < 192; ++y) {
            for (int x = 0; x < kSplitDot; ++x)
                if (am[static_cast<size_t>(y) * W + x] != a40[static_cast<size_t>(y) * 280 + x / 2]) {
                    std::fprintf(stderr, "40/80 mix: 40-col cell wrong at y=%d x=%d\n", y, x);
                    std::abort();
                }
            assert(spanEqual(am, a80, y, kSplitDot, W));
        }
        std::printf("  ok: 40- and 80-column cells share a line\n");
    }

    // ── 4. The 7-dot lead: 80 columns start 7 dots of 14M left of 40.
    //       [A] Accurapple test_c_palhal.lac / test_n_palhal.lac @ 15ed7739,
    //       [B] Sather, Understanding the Apple IIe, p. 8-26
    //       (Apple2Display::noteDoubleResRows). Explicit checks, not assert():
    //       they must hold in a Release build too.
    {
        using Mode = Apple2Display::HiResMode;
        const auto need = [](bool ok, const char* what, int y) {
            if (ok) return;
            std::fprintf(stderr, "7-dot lead: %s (y=%d)\n", what, y);
            std::abort();
        };
        struct Picture { int w = 0; std::vector<uint32_t> px; };
        const auto show = [](Memory& mem, Mode mode) {
            Apple2Display d;
            d.setAuxMemory(mem.auxDataMutable());
            d.setHiResMode(mode);
            d.render(mem);
            Picture p;
            p.w = d.width();
            const uint32_t* px = d.pixels();
            p.px.assign(px, px + static_cast<size_t>(p.w) * d.height());
            return p;
        };
        const auto at = [](const Picture& p, int y, int x) {   // x in 14M dots
            return p.px[static_cast<size_t>(y) * p.w + (p.w == 280 ? x / 2 : x)];
        };
        const auto hgr = [](Memory& m, bool mixed) {           // 80COL on, AN3 high: single HGR
            m.setIIEMode(true); populate(m);
            m.memWrite(IIE_80COL_ON, 0);
            m.memRead(CLR_TEXT); m.memRead(SET_HIRES);
            m.memRead(mixed ? 0xC053 : 0xC052);
        };
        constexpr int kLead = 7, kWide = W + kLead;            // spelled out: the pinned numbers
        for (const Mode mode : {Mode::ColorNTSC, Mode::ColorCompMedium, Mode::ColorComp4Bit,
                                Mode::MonoWhite, Mode::ColorCompositeOECpu,
                                Mode::ColorCompositeOE, Mode::ColorAppleWin}) {
            Memory mx; hgr(mx, true);
            const Picture p = show(mx, mode);
            need(p.w == kWide, "HGR over 80-column text is not 567 dots wide", 0);
            for (int y = 0; y < 160; ++y)
                for (int x = 0; x < kLead; ++x)
                    need((at(p, y, x) & 0xFFFFFF) == 0, "a dot left of the HGR picture", y);
            for (int y = 160; y < 192; ++y)
                for (int x = W; x < kWide; ++x)
                    need((at(p, y, x) & 0xFFFFFF) == 0, "a dot right of the 80 columns", y);
        }
        {   // Each half is the picture it is alone, only placed.
            Memory mx, h, t; hgr(mx, true); hgr(h, false); makeText(t);
            const Picture p = show(mx, Mode::ColorNTSC), ph = show(h, Mode::ColorNTSC),
                          pt = show(t, Mode::ColorNTSC);
            need(ph.w == 280 && pt.w == W, "a picture alone changed width", 0);
            for (int y = 0; y < 192; ++y)
                for (int x = 0; x < W; ++x)
                    need(y < 160 ? at(p, y, x + kLead) == at(ph, y, x) : at(p, y, x) == at(pt, y, x),
                         "a half is not the picture it is alone", y);
        }
        {   // Through an RGB card as well ([A] photo, noteDoubleResRows).
            using V = LeChatMauveCard::Variant;
            for (const V v : {V::Video7, V::Feline}) {
                const auto rgb = [&](Memory& mem) {
                    LeChatMauveCard card;
                    card.setVariant(v);
                    Apple2Display d;
                    d.setAuxMemory(mem.auxDataMutable());
                    d.setChatMauveCard(&card);
                    d.setHiResMode(Mode::ChatMauveRGB);
                    d.render(mem);
                    Picture p;
                    p.w = d.width();
                    const uint32_t* px = d.pixels();
                    p.px.assign(px, px + static_cast<size_t>(p.w) * d.height());
                    return p;
                };
                Memory mx, h, t; hgr(mx, true); hgr(h, false); makeText(t);
                const Picture p = rgb(mx), ph = rgb(h), pt = rgb(t);
                need(p.w == kWide, "an RGB card's HGR over 80 columns is not 567 dots wide", 0);
                for (int y = 0; y < 192; ++y)
                    for (int x = 0; x < W; ++x)
                        need(y < 160 ? at(p, y, x + kLead) == at(ph, y, x) : at(p, y, x) == at(pt, y, x),
                             "an RGB card's half is not the picture it is alone", y);
            }
        }
        {   // The window (ScreenLead.h): the 40-column picture keeps its place
            // and scale, and the mouse its rectangle.
            const auto near = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
            const auto wide = pom2::placeScreenLead(1120.0f, 40.0f, kWide, kLead);
            need(near(wide.x, -14.0f) && near(wide.w, 1134.0f) && near(wide.rectX, 0.0f) &&
                 near(wide.rectW, 1120.0f), "with room on the left the picture moved", 0);
            const auto tight = pom2::placeScreenLead(1134.0f, 13.0f, kWide, kLead);
            need(near(tight.x, 0.0f) && near(tight.w, 1134.0f) && near(tight.rectX, 14.0f) &&
                 near(tight.rectW, 1120.0f), "without room the mouse rectangle is wrong", 0);
            const auto plain = pom2::placeScreenLead(1120.0f, 40.0f, W, 0);
            need(near(plain.x, 0.0f) && near(plain.w, 1120.0f) && near(plain.rectX, 0.0f) &&
                 near(plain.rectW, 1120.0f), "an ordinary frame moved", 0);
        }
        {   // Both halves double-res: nothing to shift.
            Memory m; setup560(m); m.memRead(CLR_TEXT); m.memRead(0xC053);
            need(show(m, Mode::ColorNTSC).w == W, "DHGR over 80 columns changed width", 0);
        }
        {   // A switch in the blanking: 40 columns above, 80 below.
            Memory m;
            m.setIIEMode(true); populate(m); m.memRead(SET_TEXT); m.memWrite(0xC00C, 0);
            m.setCycleCounter(0);
            m.beginVideoEventFrame();
            m.setCycleCounter(static_cast<uint64_t>(kBandTop) * 65 + 5);
            m.memWrite(IIE_80COL_ON, 0);
            need(show(m, Mode::ColorNTSC).w == kWide, "a 40/80 band split is not 567 dots wide", kBandTop);
        }
        std::printf("  ok: 80 columns start 7 dots left of 40\n");
    }

    std::printf("horizontal_split_560 OK\n");
    return 0;
}
