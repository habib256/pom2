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

// Horizontal (mid-scanline, per-byte-column) beam-racing in the COMPOSITE
// signal path. The RGBA split is pinned by horizontal_split_smoke; this pins
// the same split in fillCompositeSignal() — the 14.318 MHz waveform the OE /
// AppleWin demod modes consume. A frame whose lower band re-flips $C050/$C051
// every scanline (graphics from byte column 0, text from byte column 20) must
// produce, ON THE SAME LINE, the HGR waveform in the left 280 samples and the
// TEXT waveform in the right 280 samples of signalBuf.
//
// Plan: TODO.md [Display] "Split horizontal mid-scanline", composite increment.

#include "Apple2Display.h"
#include "Memory.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace {

constexpr uint16_t SET_TEXT  = 0xC051;
constexpr uint16_t CLR_TEXT  = 0xC050;
constexpr uint16_t SET_HIRES = 0xC057;
constexpr uint16_t SET_PAGE1 = 0xC054;

constexpr int W            = 560;          // composite signal width
// Byte column where text takes over: hpos 45 → col 22 (`hpos - 23`), one column right of PAGE2 — AppleWin GH#656 / MAME PR #15247 photos.
// Re-anchored 2026-11-08 with the $C019 one-cycle lead (arekkusu42 BEAMPOS; Apple2Display_Beam.cpp beamColForEvent): every switch kind moved one column right.
// (Apple2Display_Beam.cpp beamColForEvent).
constexpr int kSplitCol    = 22;
constexpr int kSplitSample = kSplitCol * 14;   // 308
constexpr int kBandTop     = 96;           // row-aligned (12 * 8)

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

// Capture the 560×192 composite signal for `mem` in ColorCompositeOECpu mode
// (needSignal → fillCompositeSignal runs).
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

// One render: the composite signal AND the framebuffer it presents. The
// framebuffer is what the mixed-mode text band lands in, so the published-
// frame check below needs both.
struct Shot {
    std::vector<uint8_t>  sig;
    std::vector<uint32_t> pix;
    int                   w = 0, h = 0;
};

Shot renderOf(Memory& mem)
{
    Apple2Display d;
    d.setAuxMemory(mem.auxData());
    d.setHiResMode(Apple2Display::HiResMode::ColorCompositeOECpu);
    d.render(mem);
    assert(d.signalProduced());
    Shot s;
    const uint8_t* g = d.signal();
    s.sig.assign(g, g + static_cast<size_t>(d.signalWidth()) * d.signalHeight());
    s.w = d.width();
    s.h = d.height();
    const uint32_t* p = d.pixels();       // runs the deferred CPU demod
    s.pix.assign(p, p + static_cast<size_t>(s.w) * s.h);
    return s;
}

// memcmp a horizontal sample span [x0, x1) of scanline `y` between two signals.
bool spanEqual(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b,
               int y, int x0, int x1)
{
    return std::memcmp(a.data() + static_cast<size_t>(y) * W + x0,
                       b.data() + static_cast<size_t>(y) * W + x0,
                       static_cast<size_t>(x1 - x0)) == 0;
}

} // namespace

int main()
{
    // ── Reference 1: pure graphics+HIRES. ────────────────────────────────
    Memory hgrRef;
    populate(hgrRef);
    hgrRef.memRead(CLR_TEXT);
    hgrRef.memRead(SET_HIRES);
    hgrRef.memRead(SET_PAGE1);
    const auto sHgr = signalOf(hgrRef);

    // ── Reference 2: pure TEXT. ──────────────────────────────────────────
    Memory textRef;
    populate(textRef);
    textRef.memRead(SET_TEXT);
    textRef.memRead(SET_PAGE1);
    const auto sText = signalOf(textRef);

    // Sanity: the two waveforms differ in both windows on the probed rows.
    for (int y : {100, 150}) {
        assert(!spanEqual(sHgr, sText, y, 0, kSplitSample));
        assert(!spanEqual(sHgr, sText, y, kSplitSample, W));
    }

    // ── Beam-raced frame: top half HGR, lower band a per-scanline strip ──
    Memory beam;
    populate(beam);
    beam.memRead(CLR_TEXT);     // frame-start = graphics + HIRES
    beam.memRead(SET_HIRES);
    beam.memRead(SET_PAGE1);
    beam.setCycleCounter(0);
    beam.beginVideoEventFrame();
    for (int y = kBandTop; y < 192; ++y) {
        beam.setCycleCounter(static_cast<uint64_t>(y) * 65 + 5);   // HBL → col 0
        beam.memRead(CLR_TEXT);              // graphics from column 0
        beam.setCycleCounter(static_cast<uint64_t>(y) * 65 + 45);  // hpos 45 → TEXT from col 22 (`hpos - 23`)
        beam.memRead(SET_TEXT);              // text from column 20
    }
    const auto sBeam = signalOf(beam);

    // Top band: full-width HGR waveform.
    for (int y : {8, 40, 88})
        assert(spanEqual(sBeam, sHgr, y, 0, W) && "top band must be HGR");

    // Split band: LEFT 280 samples HGR, RIGHT 280 samples TEXT — same line.
    for (int y : {kBandTop, 104, 150, 191}) {
        assert(spanEqual(sBeam, sHgr, y, 0, kSplitSample)
               && "split line: left window must match the HGR signal");
        assert(spanEqual(sBeam, sText, y, kSplitSample, W)
               && "split line: right window must match the TEXT signal");
        assert(!spanEqual(sBeam, sText, y, 0, kSplitSample)
               && "split line: left window must NOT be TEXT");
        assert(!spanEqual(sBeam, sHgr, y, kSplitSample, W)
               && "split line: right window must NOT be HGR");
    }

    // ── The PUBLISHED frame, not the live one ────────────────────────────
    //
    // render() paints the frame Memory published. A soft switch thrown AFTER
    // that frame closed sits in Memory's recording log — not in the published
    // events — while the live DisplayState already carries it. Two places
    // read the live state anyway: render() itself fell back to it whenever
    // the published frame had no events (so a mode flip showed up a frame
    // early, on pixels that still belonged to the old mode), and
    // patchMixedTextBand polled it directly (so the bottom text band of a
    // mixed frame was skipped for that frame, leaving demodulated graphics
    // where the text should be).
    //
    // Two machines, identical up to and including a fully published mixed
    // frame; one of them then flips to TEXT the way a guest does at the top
    // of the next frame. The frame on screen must be the same for both.
    {
        constexpr uint16_t SET_MIXED = 0xC053;
        auto build = [](Memory& m) {
            populate(m);
            m.memRead(CLR_TEXT);
            m.memRead(SET_HIRES);
            m.memRead(SET_PAGE1);
            m.memRead(SET_MIXED);
            // Two whole NTSC video frames: frame 0 publishes the switches
            // above, frame 1 publishes with NO events at all — which is the
            // case that used to fall through to the live state.
            for (int i = 0; i < 2 * 262; ++i) m.advanceCycles(65);
        };
        Memory quiet;  build(quiet);
        Memory moved;  build(moved);
        moved.memRead(SET_TEXT);      // …the guest flips after the frame closed

        const Shot a = renderOf(quiet);
        const Shot b = renderOf(moved);
        assert(a.sig == b.sig
               && "the composite signal must describe the published frame");
        assert(a.w == b.w && a.h == b.h && a.pix == b.pix
               && "the framebuffer must too, mixed-mode text band included");

        // …and the comparison means something: the band really was painted.
        // Rows 160..191 are the text band over the demodulated graphics, and
        // a skipped patch leaves them black.
        bool bandInk = false;
        for (int y = 160; y < a.h && !bandInk; ++y)
            for (int x = 0; x < a.w; ++x)
                if ((a.pix[static_cast<size_t>(y) * a.w + x] & 0x00FFFFFFu) != 0) {
                    bandInk = true;
                    break;
                }
        assert(bandInk && "the mixed text band was never painted");
    }

    // ── …and a STOPPED machine still follows a poked soft switch ─────────
    //
    // The published snapshot only moves as the CPU crosses video-frame
    // boundaries, so a machine halted at a breakpoint publishes nothing at
    // all: the mode froze while the debugger / the AI server / the paint
    // editor poked $C050-$C057. RAM is read live, so the screen showed the
    // new CONTENT in the OLD MODE for as long as the machine stayed stopped
    // (round-2 R5). One display across all three renders — the fix keys on
    // the cycle counter not moving between two of them, which a fresh
    // display (every other case in this file) can never observe.
    {
        Memory stopped;
        populate(stopped);
        stopped.memRead(CLR_TEXT);
        stopped.memRead(SET_HIRES);
        stopped.memRead(SET_PAGE1);
        for (int i = 0; i < 2 * 262; ++i) stopped.advanceCycles(65);

        Apple2Display d;
        d.setAuxMemory(stopped.auxData());
        d.setHiResMode(Apple2Display::HiResMode::ColorCompositeOECpu);

        auto grab = [&]() {
            d.render(stopped);
            assert(d.signalProduced());
            const uint8_t* g = d.signal();
            return std::vector<uint8_t>(
                g, g + static_cast<size_t>(d.signalWidth()) * d.signalHeight());
        };

        const auto running = grab();     // last frame before the machine stops
        const auto idle    = grab();     // stopped: nothing changed
        assert(running == idle && "a stopped machine must not repaint itself differently");
        assert(spanEqual(idle, sHgr, 100, 0, W) && "frozen frame is still HGR");

        stopped.memRead(SET_TEXT);       // …the user pokes $C051 in the debugger
        const auto poked = grab();
        assert(poked != idle && "a switch poked while stopped must reach the screen");
        for (int y : {100, 150})
            assert(spanEqual(poked, sText, y, 0, W) &&
                   "the stopped machine must paint the mode it was poked into");
    }

    // The delay bit carries the dot that actually preceded the switch.
    // The hidden page has zero there. Test both page directions.
    for (int page : {0, 1}) {
        Memory split;
        split.memRead(CLR_TEXT);
        split.memRead(SET_HIRES);
        split.memRead(SET_PAGE1 + page);
        const auto row = hgrAddr(32);
        split.memWrite(row + page * 0x2000 + 19, 0x40);
        split.memWrite(row + (1 - page) * 0x2000 + 19, 0);
        split.memWrite(row + (1 - page) * 0x2000 + 20, 0x80);
        split.beginVideoEventFrame();
        split.setCycleCounter(32 * 65 + 44);
        split.memRead(SET_PAGE1 + 1 - page);
        split.setCycleCounter(33 * 65 + 5);
        split.memRead(SET_PAGE1 + page);
        const auto signal = signalOf(split);
        constexpr int edge = 32 * W + 20 * 14;
        assert(signal[edge - 1] && signal[edge] && !signal[edge + 1]);
    }

    // ── The column in flight at a change of shift rate (//e) ────────────
    // A HIRES/LORES or TEXT/LORES switch changes the rate the 74LS166 shifts
    // at while the last pattern of the old mode is still in it: that column
    // keeps its own pattern but is shifted at the new rate for the rest of
    // the column (Apple2VideoDecode.h § ShiftLoad). The dots below are
    // written out by hand from the shift ticks counted on the captures
    // (7 -> 14 MHz: ticks 2, 4, 5 .. 13; 14 -> 7 MHz: ticks 1, 2, 4 .. 12),
    // so the test does not reuse the code it checks.
    auto dotsAt = [](const std::vector<uint8_t>& s, int y, int col) {
        std::string out;
        for (int t = 0; t < 14; ++t) out += s[static_cast<size_t>(y) * W + col * 14 + t] ? '1' : '0';
        return out;
    };
    struct Case {
        const char* what;
        bool hiResLeft;       // HGR (else LORES, or TEXT with `text`) before the switch
        bool text;            // TEXT on the other side
        uint8_t hgr, lores;   // the row's HGR bytes; its LORES/TEXT bytes
        uint16_t sw, back;    // the switch at hpos 44, and the one that undoes it
        int flightCol;
        const char* inFlight; // the in-flight column after the switch
        const char* before;   // the same column with no switch
    };
    const Case cases[] = {
        // HIRES -> LORES: $55 = dots 1 0 1 0 1 0 1, the ROM's eighth dot dark;
        // squeezed: b0 b0 b1 b1 b2 b3 b4 b5 b6 (b7) b0 b1 b2 b3.
        {"HIRES->LORES", true, false, 0x55, 0x00, 0xC056, SET_HIRES, 19,
         "11001010101010", "11001100110011"},
        // [F] the same byte delayed (bit 7): tick 0 holds the dot last sent
        // (the previous $D5 ends lit), loaded at tick 1, shifted 3 .. 13.
        {"HIRES->LORES delayed", true, false, 0xD5, 0x00, 0xC056, SET_HIRES, 19,
         "11101010101010", "11100110011001"},
        // LORES -> HIRES: nibble 3 in column 19 (odd: rotated two bits) is
        // the pattern 0 0 1 1 0 0 1 1, stretched after its first two dots.
        {"LORES->HIRES", false, false, 0x00, 0x33, SET_HIRES, 0xC056, 19,
         "00111100001111", "00110011001100"},
        // LORES -> TEXT: TEXT's column is hpos - 23, so the column in flight
        // is the one before it, column 20 (even: 1 1 0 0 1 1 0 0).
        {"LORES->TEXT", false, true, 0x00, 0x33, SET_TEXT, CLR_TEXT, 20,
         "11000011110000", "11001100110011"},
    };
    for (const Case& c : cases) {
        constexpr int y = 40;   // block row 10: its upper nibble
        auto build = [&](Memory& m, bool doSwitch) {
            m.setIIEMode(true);
            m.memRead(CLR_TEXT);
            m.memRead(c.hiResLeft ? SET_HIRES : 0xC056);
            m.memRead(SET_PAGE1);
            for (int col = 0; col < 40; ++col) {
                m.memWrite(hgrAddr(y) + col, c.hgr);
                m.memWrite(textRowAddr(y / 8) + col, c.lores);
            }
            m.beginVideoEventFrame();
            if (!doSwitch) return;
            m.setCycleCounter(y * 65 + 44);
            m.memRead(c.sw);
            m.setCycleCounter((y + 1) * 65 + 5);
            m.memRead(c.back);
        };
        Memory split, plain;
        build(split, true);
        build(plain, false);
        const auto s = signalOf(split);
        const auto p = signalOf(plain);
        const std::string got = dotsAt(s, y, c.flightCol);
        if (got != c.inFlight || dotsAt(p, y, c.flightCol) != c.before) {
            std::printf("%s: in flight %s (want %s), plain %s (want %s)\n", c.what, got.c_str(),
                        c.inFlight, dotsAt(p, y, c.flightCol).c_str(), c.before);
            assert(false && "the column in flight is shifted at the new rate");
        }
        // Every other column is the mode's own; the line above is untouched.
        assert(spanEqual(s, p, y, 0, c.flightCol * 14));
        assert(spanEqual(s, p, y - 1, 0, W));
    }
    // A PAGE2 flip, and HIRES <-> TEXT, keep the rate: no column in flight.
    for (uint16_t sw : {uint16_t(0xC055), SET_TEXT}) {
        constexpr int y = 40;
        Memory split, plain;
        for (Memory* m : {&split, &plain}) {
            m->setIIEMode(true);
            m->memRead(CLR_TEXT);
            m->memRead(SET_HIRES);
            m->memRead(SET_PAGE1);
            for (int col = 0; col < 40; ++col) m->memWrite(hgrAddr(y) + col, 0x55);
            m->beginVideoEventFrame();
        }
        split.setCycleCounter(y * 65 + 44);
        split.memRead(sw);
        split.setCycleCounter((y + 1) * 65 + 5);
        split.memRead(sw == SET_TEXT ? CLR_TEXT : SET_PAGE1);
        assert(spanEqual(signalOf(split), signalOf(plain), y, 0, 20 * 14));
    }

    // TEXT -> LORES: the TEXT pattern in flight shows its EIGHTH dot, which
    // the //e video ROM stores in each pattern's MSB — the cell's background
    // ([C] 342-0265-A: set on every normal pattern, clear on every inverse
    // one, read inverted). A synthetic 4 KB set whose normal '_' ($DF) has a
    // lit bottom row: the eighth dot stays dark. Until 2026-12-16 it was
    // taken from the glyph's eighth row, lit here (the real ROM's '_' too).
    {
        constexpr int y = 47;                        // glyph row 7 of text row 5
        auto build = [&](Memory& m, bool doSwitch) {
            m.setIIEMode(true);
            std::vector<uint8_t> rom(4096, 0xFF);   // dark everywhere (stored inverted)
            rom[0xDF * 8 + 7] = 0x80;               // '_': row 7 = seven lit dots, MSB set
            const int loaded = m.loadCharRom(rom, "synthetic");
            assert(loaded);
            (void)loaded;
            m.memRead(SET_TEXT);
            m.memRead(0xC056);                      // LORES under it
            m.memRead(SET_PAGE1);
            for (int col = 0; col < 40; ++col) m.memWrite(textRowAddr(y / 8) + col, 0xDF);
            m.beginVideoEventFrame();
            if (!doSwitch) return;
            m.setCycleCounter(y * 65 + 44);         // TEXT off: column 21 (hpos - 23)
            m.memRead(CLR_TEXT);
            m.setCycleCounter((y + 1) * 65 + 5);
            m.memRead(SET_TEXT);
        };
        Memory split, plain;
        build(split, true);
        build(plain, false);
        const auto s = signalOf(split);
        // Slow -> fast, counted from the load: shifts at ticks 2, 4, 5 .. 13,
        // so tick 9 shows bit 7 and ticks 10-13 wrap to bits 0-3.
        const std::string got = dotsAt(s, y, 20);
        if (got != "11111111101111" || dotsAt(signalOf(plain), y, 20) != "11111111111111") {
            std::printf("TEXT->LORES '_': in flight %s (want 11111111101111)\n", got.c_str());
            assert(false && "a TEXT pattern in flight shows the ROM's eighth dot");
        }
    }

    std::printf("horizontal_split_composite OK\n");
    return 0;
}
