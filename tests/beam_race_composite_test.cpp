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

// Beam-racing the composite signal — pins that fillCompositeSignal() honours
// mid-frame display soft-switch edges. A frame that starts in TEXT and flips
// to graphics+HIRES at scanline 96 must produce a TEXT waveform in the top
// band and an HGR waveform in the bottom band of signalBuf, not a whole frame
// painted from the end-of-frame state.

#include "Apple2Display.h"
#include "Memory.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

constexpr uint16_t SET_TEXT  = 0xC051;
constexpr uint16_t CLR_TEXT  = 0xC050;
constexpr uint16_t SET_HIRES = 0xC057;
constexpr uint16_t CLR_HIRES = 0xC056;
constexpr uint16_t SET_PAGE1 = 0xC054;

constexpr int kSplitScanline = 96;   // row-aligned (12 * 8) → no straddle band

uint16_t textRowAddr(int row)
{
    return static_cast<uint16_t>(0x0400 + 0x80 * (row & 7) + 0x28 * (row >> 3));
}

uint16_t hgrAddr(int y)
{
    return static_cast<uint16_t>(0x2000
        + 0x400 * (y & 7)
        + 0x80  * ((y >> 3) & 7)
        + 0x28  * (y >> 6));
}

// Write identical, deterministic text + HGR contents into every Memory we
// build so the only difference between frames is the *mode*, not the data.
void populate(Memory& mem)
{
    for (int row = 0; row < 24; ++row) {
        const uint16_t a = textRowAddr(row);
        for (int col = 0; col < 40; ++col)
            mem.memWrite(a + col, static_cast<uint8_t>(0xC1 + ((row * 5 + col) & 0x1F)));
    }
    for (int y = 0; y < 192; ++y) {
        const uint16_t a = hgrAddr(y);
        for (int col = 0; col < 40; ++col)
            mem.memWrite(a + col, static_cast<uint8_t>(0x55 ^ ((y + col * 3) & 0x7F)));
    }
}

// Capture the 560×192 composite signal a fresh display produces for `mem`
// in ColorCompositeOECpu mode (needSignal → fillCompositeSignal runs).
std::vector<uint8_t> signalOf(Memory& mem)
{
    Apple2Display d;
    d.setAuxMemory(mem.auxData());
    d.setHiResMode(Apple2Display::HiResMode::ColorCompositeOECpu);
    d.render(mem);
    assert(d.signalProduced());
    const uint8_t* s = d.signal();
    return std::vector<uint8_t>(s, s + static_cast<size_t>(d.signalWidth()) * d.signalHeight());
}

constexpr int W = 560;

// Compare a band of scanlines [y0, y1) between two signals.
bool bandEqual(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b,
               int y0, int y1)
{
    return std::memcmp(a.data() + static_cast<size_t>(y0) * W,
                       b.data() + static_cast<size_t>(y0) * W,
                       static_cast<size_t>(y1 - y0) * W) == 0;
}

} // namespace

int main()
{
    // ── Reference 1: a pure-TEXT frame (no events). ───────────────────────
    Memory textRef;
    populate(textRef);
    textRef.memRead(SET_TEXT);
    textRef.memRead(SET_PAGE1);
    const auto sigText = signalOf(textRef);

    // ── Reference 2: a pure graphics+HIRES frame (no events). ─────────────
    Memory hgrRef;
    populate(hgrRef);
    hgrRef.memRead(CLR_TEXT);
    hgrRef.memRead(SET_HIRES);
    hgrRef.memRead(SET_PAGE1);
    const auto sigHgr = signalOf(hgrRef);

    // Sanity: text and HGR waveforms differ in both bands (else the test
    // can't distinguish them).
    assert(!bandEqual(sigText, sigHgr, 0, kSplitScanline));
    assert(!bandEqual(sigText, sigHgr, kSplitScanline, 192));

    // ── Beam-raced frame: starts in TEXT, flips to graphics+HIRES @ 96. ───
    Memory beam;
    populate(beam);
    beam.memRead(SET_TEXT);     // frame-start state = TEXT
    beam.memRead(SET_PAGE1);
    beam.memRead(CLR_HIRES);
    beam.setCycleCounter(0);
    beam.beginVideoEventFrame();          // captures TEXT as frame-start state
    // Move the "beam" to the split scanline, then throw the switches there.
    beam.setCycleCounter(static_cast<uint64_t>(kSplitScanline) * 65);  // 65 cyc/line
    beam.memRead(CLR_TEXT);     // TextMode → false  (logged @ scanline 96)
    beam.memRead(SET_HIRES);    // HiRes    → true   (logged @ scanline 96)
    const auto sigBeam = signalOf(beam);

    // Top band must be the TEXT waveform; bottom band the HGR waveform.
    assert(bandEqual(sigBeam, sigText, 0, kSplitScanline)
           && "beam-race: top band must be TEXT (frame-start state)");
    assert(bandEqual(sigBeam, sigHgr, kSplitScanline, 192)
           && "beam-race: bottom band must be HGR (post-switch state)");

    // Regression guard: the top band is not painted from the end-of-frame
    // (HGR) state.
    assert(!bandEqual(sigBeam, sigHgr, 0, kSplitScanline)
           && "top band must NOT be HGR — that is the pre-beam-race bug");

    // ── Non-row-aligned split: TEXT → HGR @ scanline 100 (12×8 + 4) ───────
    // Text row 12 straddles the split. Outward rounding + per-scanline clip
    // paints scanlines 96-99 as text and 100-103 as HGR — every scanline
    // exactly once, from the state the beam saw. Inward bandRows rounding
    // would paint that row in NEITHER band, leaving 96-99 stale.
    {
        constexpr int kSplit = 100;
        Memory beam2;
        populate(beam2);
        beam2.memRead(SET_TEXT);
        beam2.memRead(SET_PAGE1);
        beam2.memRead(CLR_HIRES);
        beam2.setCycleCounter(0);
        beam2.beginVideoEventFrame();
        beam2.setCycleCounter(static_cast<uint64_t>(kSplit) * 65);
        beam2.memRead(CLR_TEXT);
        beam2.memRead(SET_HIRES);
        const auto sig2 = signalOf(beam2);

        assert(bandEqual(sig2, sigText, 0, kSplit)
               && "non-row-aligned split: scanlines [0,100) must be TEXT — "
                  "a straddled text row must be painted up to the exact split");
        assert(bandEqual(sig2, sigHgr, kSplit, 192)
               && "non-row-aligned split: scanlines [100,192) must be HGR");
    }

    // ── Non-block-aligned split: LO-RES → TEXT @ scanline 50 ──────────────
    // Lo-res block row 12 (scanlines 48-51) straddles the split. Outward
    // block rounding + clip must paint 48-49 as lo-res and 50-51 as text. A
    // plain gLo/4 floor overdraws the neighbour band's scanlines; inward row
    // rounding in the text band skips its straddled row 6.
    {
        constexpr int kSplit = 50;
        Memory loRef;
        populate(loRef);
        loRef.memRead(CLR_TEXT);     // graphics + lo-res
        loRef.memRead(CLR_HIRES);
        loRef.memRead(SET_PAGE1);
        const auto sigLo = signalOf(loRef);
        assert(!bandEqual(sigLo, sigText, 0, kSplit));

        Memory beam3;
        populate(beam3);
        beam3.memRead(CLR_TEXT);     // frame-start = lo-res graphics
        beam3.memRead(CLR_HIRES);
        beam3.memRead(SET_PAGE1);
        beam3.setCycleCounter(0);
        beam3.beginVideoEventFrame();
        beam3.setCycleCounter(static_cast<uint64_t>(kSplit) * 65);
        beam3.memRead(SET_TEXT);
        const auto sig3 = signalOf(beam3);

        assert(bandEqual(sig3, sigLo, 0, kSplit)
               && "lo-res band must stop at the exact split scanline "
                  "(no block overdraw into the text band)");
        assert(bandEqual(sig3, sigText, kSplit, 192)
               && "text band must start at the exact split scanline "
                  "(straddled row painted, clipped to the band)");
    }

    // ── Same non-row-aligned split through the RGBA framebuffer path ──────
    // renderBeamRacing shares forEachBeamSegment with the signal builder but
    // paints through renderInternalBand/Segment — pin the band rounding
    // there too (TEXT → LO-RES @ scanline 50, legacy 280-wide path).
    {
        constexpr int kSplit = 50;
        auto frameOf = [](Memory& mem) {
            Apple2Display d;
            d.setAuxMemory(mem.auxData());
            d.setHiResMode(Apple2Display::HiResMode::ColorNTSC);
            d.render(mem);
            assert(d.width() == 280);
            const uint32_t* p = d.pixels();
            return std::vector<uint32_t>(p, p + 280 * 192);
        };
        Memory textRef2; populate(textRef2);
        textRef2.memRead(SET_TEXT); textRef2.memRead(SET_PAGE1);
        const auto fbText = frameOf(textRef2);
        Memory loRef2; populate(loRef2);
        loRef2.memRead(CLR_TEXT); loRef2.memRead(CLR_HIRES); loRef2.memRead(SET_PAGE1);
        const auto fbLo = frameOf(loRef2);

        Memory beam4;
        populate(beam4);
        beam4.memRead(SET_TEXT);
        beam4.memRead(SET_PAGE1);
        beam4.memRead(CLR_HIRES);
        beam4.setCycleCounter(0);
        beam4.beginVideoEventFrame();
        beam4.setCycleCounter(static_cast<uint64_t>(kSplit) * 65);
        beam4.memRead(CLR_TEXT);
        const auto fbBeam = frameOf(beam4);

        assert(std::memcmp(fbBeam.data(), fbText.data(),
                           static_cast<size_t>(kSplit) * 280 * sizeof(uint32_t)) == 0
               && "RGBA beam path: rows [0,50) must be TEXT (straddled text "
                  "row painted up to the split, no stale pixels)");
        assert(std::memcmp(fbBeam.data() + kSplit * 280,
                           fbLo.data() + kSplit * 280,
                           static_cast<size_t>(192 - kSplit) * 280 * sizeof(uint32_t)) == 0
               && "RGBA beam path: rows [50,192) must be LO-RES (straddled "
                  "block painted from the split, no text overdraw)");
    }

    // ── Switch thrown during VBL: NO visible split this frame ─────────────
    // Flipping modes inside VBL (scanline >= 192) is the canonical
    // tear-free idiom — the beam already painted the whole picture in the
    // pre-switch state. The event is stamped as scanline 192 ("frame end")
    // and skipped by the visible replay; clamping it to 191 would paint a
    // spurious post-switch tail on the last visible line.
    {
        Memory beamVbl;
        populate(beamVbl);
        beamVbl.memRead(SET_TEXT);
        beamVbl.memRead(SET_PAGE1);
        beamVbl.memRead(CLR_HIRES);
        beamVbl.setCycleCounter(0);
        beamVbl.beginVideoEventFrame();
        beamVbl.setCycleCounter(230 * 65);   // scanline 230 — inside VBL
        beamVbl.memRead(CLR_TEXT);
        beamVbl.memRead(SET_HIRES);
        const auto sigVbl = signalOf(beamVbl);
        assert(bandEqual(sigVbl, sigText, 0, 192)
               && "a VBL-thrown switch must not alter ANY visible scanline "
                  "(old clamp split line 191)");
    }

    std::printf("beam_race_composite OK\n");
    return 0;
}
