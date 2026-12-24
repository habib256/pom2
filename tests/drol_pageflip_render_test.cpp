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

// Double-buffer page-flip rendering (DROL-class) — pins the one-direction
// PAGE2 heuristic in Apple2Display::forEachBeamSegment.
//
// DROL page-flips $C054/$C055 once per game-loop iteration, UNSYNCED to the
// beam (probe: tests/drol_probe.cpp — flips drift across the whole frame,
// 23/31 inside the visible band). Replaying such a flip at its raster
// position paints the band above it from the page the game has ALREADY
// started redrawing (we read RAM at render time, the real beam read it
// pristine) → half-erased sprites flicker. The fix: a frame whose PAGE2
// events all go one direction applies the FINAL page frame-wide. Frames
// that flip both directions (DIX MODPAGE beam racing) keep the exact
// replay — pinned separately by dix_modpage_split.
//
// That shortcut is now the fallback only: once the video write log
// (Memory.h § Video write log) is armed, the band above a flip is painted
// from the RAM the beam fetched, which is pinned at the end of main().

#include "TestTempPath.h"
#include "Apple2Display.h"
#include "Memory.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

constexpr uint16_t CLR_TEXT  = 0xC050;
constexpr uint16_t SET_HIRES = 0xC057;
constexpr uint16_t SET_PAGE1 = 0xC054;
constexpr uint16_t SET_PAGE2 = 0xC055;

constexpr int W = 280;
constexpr int H = 192;

void populate(Memory& mem)
{
    for (uint32_t a = 0x2000; a < 0x4000; ++a)
        mem.memWrite(static_cast<uint16_t>(a), static_cast<uint8_t>(a & 0x7F));
    for (uint32_t a = 0x4000; a < 0x6000; ++a)
        mem.memWrite(static_cast<uint16_t>(a), static_cast<uint8_t>(~(a * 3) & 0x7F));
}

void hgrMode(Memory& mem)
{
    mem.memRead(CLR_TEXT);
    mem.memRead(SET_HIRES);
}

std::vector<uint32_t> frameOf(Memory& mem)
{
    Apple2Display d;
    d.setAuxMemory(mem.auxData());
    d.render(mem);
    assert(d.width() == W && d.height() == H);
    const uint32_t* p = d.pixels();
    return std::vector<uint32_t>(p, p + static_cast<size_t>(W) * H);
}

}  // namespace

int main()
{
    // References: full-screen page 1 / page 2.
    Memory p1Ref; populate(p1Ref); hgrMode(p1Ref); p1Ref.memRead(SET_PAGE1);
    const auto fP1 = frameOf(p1Ref);
    Memory p2Ref; populate(p2Ref); hgrMode(p2Ref); p2Ref.memRead(SET_PAGE2);
    const auto fP2 = frameOf(p2Ref);
    assert(fP1 != fP2);

    // ── One mid-frame flip 1→2 (DROL pattern): the final page renders
    // frame-wide — NO split at line 100. ─────────────────────────────────
    {
        Memory mem; populate(mem); hgrMode(mem); mem.memRead(SET_PAGE1);
        mem.setCycleCounter(0);
        mem.beginVideoEventFrame();                      // frame-start = page 1
        mem.setCycleCounter(100 * 65 + 40);              // beam at line 100
        mem.memRead(SET_PAGE2);
        const auto f = frameOf(mem);
        assert(f == fP2 && "lone PAGE2 flip must apply frame-wide (no tear)");
    }

    // ── Same, opposite direction 2→1. ────────────────────────────────────
    {
        Memory mem; populate(mem); hgrMode(mem); mem.memRead(SET_PAGE2);
        mem.setCycleCounter(0);
        mem.beginVideoEventFrame();                      // frame-start = page 2
        mem.setCycleCounter(150 * 65 + 40);
        mem.memRead(SET_PAGE1);
        const auto f = frameOf(mem);
        assert(f == fP1 && "lone PAGE1 flip must apply frame-wide (no tear)");
    }

    // ── Both directions in one frame (beam racing) keeps the split: page 2
    // band between lines 96..144, page 1 elsewhere. ──────────────────────
    {
        Memory mem; populate(mem); hgrMode(mem); mem.memRead(SET_PAGE1);
        mem.setCycleCounter(0);
        mem.beginVideoEventFrame();
        mem.setCycleCounter(96 * 65 + 5);   mem.memRead(SET_PAGE2);  // HBL → col 0
        mem.setCycleCounter(144 * 65 + 5);  mem.memRead(SET_PAGE1);
        const auto f = frameOf(mem);
        auto row = [&](const std::vector<uint32_t>& img, int y) {
            return std::memcmp(f.data() + static_cast<size_t>(y) * W,
                               img.data() + static_cast<size_t>(y) * W,
                               W * sizeof(uint32_t)) == 0;
        };
        assert(row(fP1, 50)  && "above the band: page 1");
        assert(row(fP2, 120) && "inside the band: page 2");
        assert(row(fP1, 170) && "below the band: page 1");
    }

    // ── Beam-time RAM: the video write log (Memory.h § Video write log) ──
    // The real clock this time — advanceCycles publishes each 17030-cycle
    // frame. A frame with a soft-switch event arms the log; from the next
    // frame on the display paints each band from the RAM the beam fetched.
    auto advanceTo = [](Memory& mem, uint64_t cycle) {
        while (mem.getCycleCounter() < cycle) {
            const uint64_t left = cycle - mem.getCycleCounter();
            mem.advanceCycles(static_cast<int>(left < 1000 ? left : 1000));
        }
    };
    constexpr uint64_t kFrame = 17030;   // NTSC: 65 x 262
    auto row = [&](const std::vector<uint32_t>& a, const std::vector<uint32_t>& b, int y) {
        return std::memcmp(a.data() + static_cast<size_t>(y) * W,
                           b.data() + static_cast<size_t>(y) * W,
                           W * sizeof(uint32_t)) == 0;
    };

    // DIRTBIKE (pom2games, 2026-10-21): flip 1 -> 2 at line 100, then start
    // redrawing page 1, now hidden. The band above the flip was fetched
    // from page 1 BEFORE the redraw: a real Apple II shows it intact (and
    // page 2 below — the tear), where POM2 painted the half-erased page.
    {
        Memory mem; populate(mem); hgrMode(mem); mem.memRead(SET_PAGE1);
        mem.setCycleCounter(0);
        advanceTo(mem, 50 * 65);
        mem.memRead(SET_PAGE2); mem.memRead(SET_PAGE1);   // arm: a frame with events
        advanceTo(mem, kFrame);                            // publish frame 0
        assert(mem.videoWriteLogArmed());
        advanceTo(mem, kFrame + 100 * 65 + 5);             // frame 1, line 100
        mem.memRead(SET_PAGE2);
        for (uint32_t a = 0x2000; a < 0x4000; ++a)         // erase the hidden page
            mem.memWrite(static_cast<uint16_t>(a), 0x00);
        advanceTo(mem, 2 * kFrame);                        // publish frame 1
        advanceTo(mem, 2 * kFrame + 3000);                 // the CPU runs on
        const uint8_t live = mem.memRead(0x2000);
        const auto f = frameOf(mem);
        assert(row(f, fP1, 50) && "above the flip: page 1 as the beam fetched it");
        assert(row(f, fP2, 150) && "below the flip: page 2");
        assert(mem.memRead(0x2000) == live && live == 0x00 &&
               "the paint put RAM back exactly");
    }

    // A write into the VISIBLE page while the beam is at line 100: line 50
    // was already fetched (old bytes), line 150 not yet (new bytes).
    {
        Memory mem; populate(mem); hgrMode(mem); mem.memRead(SET_PAGE1);
        mem.setCycleCounter(0);
        advanceTo(mem, 50 * 65);
        mem.memRead(SET_PAGE2); mem.memRead(SET_PAGE1);
        advanceTo(mem, kFrame);
        advanceTo(mem, kFrame + 10 * 65);
        mem.memRead(SET_PAGE1);                            // keep it armed
        advanceTo(mem, kFrame + 100 * 65 + 5);
        auto hgrRow = [](int y) {
            return static_cast<uint16_t>(0x2000 + (y & 7) * 0x400 +
                                         ((y >> 3) & 7) * 0x80 + (y >> 6) * 0x28);
        };
        for (int y : {50, 150})
            for (int c = 0; c < 40; ++c)
                mem.memWrite(static_cast<uint16_t>(hgrRow(y) + c), 0x00);
        advanceTo(mem, 2 * kFrame);
        const auto f = frameOf(mem);
        assert(row(f, fP1, 50) && "an already-scanned line keeps its old bytes");
        assert(!row(f, fP1, 150) && "a line still ahead of the beam shows the write");
    }

    // The write's own line, byte by byte (bug hunt 2026-11-01). The scanner
    // fetches column c in phi1 of hpos 25+c, before the CPU's phi2: a store
    // AT 25+c misses column c, exactly as a soft switch on that cycle does
    // (Apple2Display::frameCycleToPos, the measured hpos-24 rule). The log
    // used to show it, one cycle earlier than a switch.
    {
        Memory mem; populate(mem); hgrMode(mem); mem.memRead(SET_PAGE1);
        mem.setCycleCounter(0);
        advanceTo(mem, 50 * 65);
        mem.memRead(SET_PAGE2); mem.memRead(SET_PAGE1);
        advanceTo(mem, kFrame);
        advanceTo(mem, kFrame + 10 * 65);
        mem.memRead(SET_PAGE1);                            // keep it armed
        constexpr int kLine = 100;
        const uint16_t base = static_cast<uint16_t>(0x2000 + (kLine & 7) * 0x400 +
                                                    ((kLine >> 3) & 7) * 0x80 + (kLine >> 6) * 0x28);
        advanceTo(mem, kFrame + kLine * 65 + 25 + 3);      // hpos 28: column 3's fetch
        mem.memWrite(static_cast<uint16_t>(base + 3), 0x00);   // already fetched
        mem.memWrite(static_cast<uint16_t>(base + 4), 0x00);   // fetched next cycle
        advanceTo(mem, 2 * kFrame);
        const auto f = frameOf(mem);
        auto same = [&](int x0, int x1) {
            for (int x = x0; x < x1; ++x)
                if (f[static_cast<size_t>(kLine) * W + x] != fP1[static_cast<size_t>(kLine) * W + x])
                    return false;
            return true;
        };
        assert(same(22, 26) && "a store at hpos 25+c misses column c on its line");
        assert(!same(29, 33) && "a store at hpos 25+c reaches column c+1");
    }

    // The left edge of a ][ (Apple2Display::hblDot): line 100's column 0 is
    // delayed and extends bit 6 of $xx27, the last byte scanned at hpos 24 of
    // that line, which is line 36's column 39. A store or a page flip counts
    // up to hpos 23; at 24 it is too late for this line.
    for (const int hpos : {23, 24}) {
        const bool inTime = hpos == 23;
        constexpr int kLine = 100;
        const auto rowOf = [](int y) {
            return static_cast<uint16_t>(0x2000 + (y & 7) * 0x400 +
                                         ((y >> 3) & 7) * 0x80 + (y >> 6) * 0x28);
        };
        for (const bool flip : {false, true}) {
            Memory mem; hgrMode(mem); mem.memRead(SET_PAGE1);
            for (uint32_t a = 0x2000; a < 0x6000; ++a) mem.memWrite(static_cast<uint16_t>(a), 0);
            for (int y = 64; y < 128; ++y)
                for (const uint16_t page : {0, 0x2000})
                    mem.memWrite(static_cast<uint16_t>(rowOf(y) + page), 0x80);
            for (int y = 0; y < 64; ++y)                       // page 2 only
                mem.memWrite(static_cast<uint16_t>(rowOf(y) + 0x2000 + 39), 0x40);
            mem.setCycleCounter(0);
            advanceTo(mem, 50 * 65);
            mem.memRead(SET_PAGE2); mem.memRead(SET_PAGE1);
            advanceTo(mem, kFrame);
            advanceTo(mem, kFrame + 10 * 65);
            mem.memRead(SET_PAGE1);                            // keep it armed
            advanceTo(mem, kFrame + kLine * 65 + hpos);
            if (flip) mem.memRead(SET_PAGE2);
            else mem.memWrite(static_cast<uint16_t>(rowOf(kLine - 64) + 39), 0x40);
            advanceTo(mem, 2 * kFrame);
            const auto f = frameOf(mem);
            const auto lit = [&](int y) { return f[static_cast<size_t>(y) * W] != 0xFF000000u; };
            assert(!lit(kLine - 1) && "before the store or the flip");
            assert(lit(kLine) == inTime && "the byte fetched at hpos 24 of this line");
            assert(lit(kLine + 1) == flip && "page 2 stays; the store hit one line's byte");
        }
    }

    // Stopped machine: a debugger poke (or a stepped store) is stamped after
    // the published frame. Rewound away, it stayed invisible until the
    // machine ran a whole frame again (bug hunt 2026-10-23).
    {
        Memory mem; populate(mem); hgrMode(mem); mem.memRead(SET_PAGE1);
        mem.setCycleCounter(0);
        advanceTo(mem, 50 * 65);
        mem.memRead(SET_PAGE2); mem.memRead(SET_PAGE1);
        advanceTo(mem, 3 * kFrame + 100);
        assert(mem.videoWriteLogArmed());
        assert(mem.videoRewindBegin()); mem.videoRewindEnd();   // log is live
        // The CPU already changed live RAM after the published picture.
        // Pausing alone must keep the bytes fetched for that picture.
        for (uint16_t a = 0x2000; a < 0x2028; ++a) mem.memWrite(a, 0);
        Apple2Display d;
        d.setAuxMemory(mem.auxData());
        d.render(mem);                                     // running
        const std::vector<uint32_t> before(d.pixels(), d.pixels() + W * H);
        d.render(mem);                                     // no cycles: idle
        const std::vector<uint32_t> frozen(d.pixels(), d.pixels() + W * H);
        assert(before == frozen && "pausing must not replace beam-time RAM with later live bytes");
        for (uint16_t a = 0x2000; a < 0x2028; ++a) mem.memWrite(a, 0x7F);
        d.render(mem);
        const std::vector<uint32_t> after(d.pixels(), d.pixels() + W * H);
        assert(!row(after, before, 0) && "a poke while stopped shows at once");
    }

    // A RUNNING machine between two worker bursts: the counter has not moved
    // since the last render, but the machine is not stopped. The repaint must
    // stay on beam-time RAM, not show RAM the worker wrote past the published
    // frame (bug hunt 2026-11-07: the idle inference flickered at 60 Hz).
    {
        Memory mem; populate(mem); hgrMode(mem); mem.memRead(SET_PAGE1);
        mem.setCycleCounter(0);
        advanceTo(mem, 50 * 65);
        mem.memRead(SET_PAGE2); mem.memRead(SET_PAGE1);
        advanceTo(mem, 3 * kFrame + 100);
        assert(mem.videoWriteLogArmed());
        Apple2Display d;
        d.setAuxMemory(mem.auxData());
        d.setMachineRunning(true);
        d.render(mem);
        const std::vector<uint32_t> before(d.pixels(), d.pixels() + W * H);
        for (uint16_t a = 0x2000; a < 0x2028; ++a) mem.memWrite(a, 0x7F);   // next frame's work
        d.render(mem);                                     // no cycles, still running
        const std::vector<uint32_t> after(d.pixels(), d.pixels() + W * H);
        assert(after == before && "a running machine's repaint left beam-time RAM");
    }

    // A clock jump (rewind, snapshot load) under an armed log. The old
    // timeline's entries carry future cycles; left in the log they blocked
    // its trim, an entry from the frame BEFORE the published one survived,
    // its cut underflowed to "after the picture", and the paint's final
    // re-apply left that older byte in live RAM (bug hunt 2026-10-23).
    {
        Memory mem; populate(mem); hgrMode(mem); mem.memRead(SET_PAGE1);
        mem.setCycleCounter(0);
        advanceTo(mem, 50 * 65);
        mem.memRead(SET_PAGE2); mem.memRead(SET_PAGE1);
        advanceTo(mem, 5 * kFrame + 100 * 65);             // old timeline
        mem.memWrite(0x2000, 0x11);
        mem.setCycleCounter(2 * kFrame);                    // rewind
        mem.resetVideoEventLogForClockJump();               // as loadSnapshotState
        advanceTo(mem, 2 * kFrame + 100 * 65);
        mem.memWrite(0x2000, 0x33);                         // frame 2
        advanceTo(mem, 3 * kFrame + 100 * 65);
        mem.memWrite(0x2000, 0x44);                         // frame 3, published
        advanceTo(mem, 4 * kFrame + 100 * 65);
        if (mem.videoRewindBegin()) mem.videoRewindEnd();
        assert(mem.memRead(0x2000) == 0x44 && "a paint after a rewind left RAM live");
    }

    // RamWorks: an aux entry describes bank 0, which lives in the backing
    // store while another bank is selected. Checked against the selected
    // bank instead, the whole log was declared stale and dropped.
    {
        Memory mem; mem.setIIEMode(true); mem.setRamWorksBanks(2);
        hgrMode(mem); mem.memRead(SET_PAGE1);
        mem.setCycleCounter(0);
        advanceTo(mem, 50 * 65);
        mem.memRead(SET_PAGE2); mem.memRead(SET_PAGE1);
        // The //e publishes its frames a little late, so the first frame
        // after arming is not described: write in the one after it.
        advanceTo(mem, 2 * kFrame + 100 * 65);
        mem.memWrite(0xC005, 0);                            // RAMWRT: writes to aux
        mem.memWrite(0x2000, 0x55);                         // aux bank 0, line 100
        mem.memWrite(0xC004, 0);
        mem.memWrite(0xC071, 1);                            // select bank 1
        advanceTo(mem, 3 * kFrame + 100);
        assert(mem.videoAuxData()[0x2000] == 0x55);
        assert(mem.videoRewindBegin() && "the log still describes the frame");
        mem.videoRewindTo(50);
        assert(mem.videoAuxData()[0x2000] == 0x00 && "line 50 fetched the old byte");
        mem.videoRewindEnd();
        assert(mem.videoAuxData()[0x2000] == 0x55 && "bank 0 back to live");
    }

    // AN2 picks the font of a dual-bank 8 KB character generator. It is a
    // display switch like ALTCHAR: painted per beam segment from the frame's
    // own events, not read live at paint time (bug hunt 2026-11-07). A font
    // switched on at line 48 and off at line 144 shows bank 1 between them.
    {
        const std::string romPath = (pom2test::tempDir() /
                                     "pom2_an2_dual_bank.rom").string();
        {
            std::ofstream out(romPath, std::ios::binary);
            for (int i = 0; i < 8192; ++i)
                out.put(static_cast<char>(i < 4096 ? (i * 7) & 0x7F : (i * 13 + 5) & 0x7F));
        }
        auto textMachine = [&](Memory& mem) {
            mem.setIIEMode(true);
            assert(mem.loadCharRom(romPath.c_str(), -1) && mem.charRomIsDualBank());
            for (uint16_t a = 0x0400; a < 0x0800; ++a)
                mem.memWrite(a, static_cast<uint8_t>(0xC1 + (a & 0x0F)));
        };
        Memory b0; textMachine(b0); b0.memRead(0xC05C);
        Memory b1; textMachine(b1); b1.memRead(0xC05D);
        const auto f0 = frameOf(b0);
        const auto f1 = frameOf(b1);
        assert(f0 != f1 && "the two banks draw different glyphs");

        Memory mem; textMachine(mem); mem.memRead(0xC05C);
        mem.setCycleCounter(0);
        mem.beginVideoEventFrame();
        mem.setCycleCounter(48 * 65 + 5);   mem.memRead(0xC05D);
        mem.setCycleCounter(144 * 65 + 5);  mem.memRead(0xC05C);
        const auto f = frameOf(mem);
        assert(row(f, f0, 20)  && "above the switch: bank 0");
        assert(row(f, f1, 100) && "between the switches: bank 1");
        assert(row(f, f0, 170) && "below: bank 0 again");
        std::filesystem::remove(romPath);
    }

    std::printf("drol_pageflip_render OK\n");
    return 0;
}
