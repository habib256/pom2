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

// applewin_ntsc_tables — the AppleWin port's tables, byte for byte, and
// where its decoded picture lands (AppleWinNtsc.h/.cpp).
//
//   1. The tables. [D] AppleWin @ d3c98bae, NTSC.cpp:919-1080
//      initChromaPhaseTables and its filters :1111-1162: the Monitor and TV
//      colour tables (g_aHueMonitor, g_aHueColorTV) and the two
//      black-and-white ones (g_aBnWMonitor, g_aBnwColorTV). The checksums
//      below are those of APPLEWIN'S OWN tables at that pin: on 2026-12-05 a
//      verbatim transcription of that function (its float literals, its
//      `real` = double, its static filter state) was compiled beside POM2's
//      port and the two compared entry by entry — 2 x 16384 colour and
//      2 x 4096 black-and-white entries, all equal; then hashed. AppleWin
//      itself has not been run: the transcription is the reference.
//      The third colour table ("Idealized") is POM2's own (the Monitor's
//      luma, chroma x1.6): its checksum pins POM2's definition, nothing more.
//   2. The placement. AppleWin starts a filtered line two pixels early
//      (NTSC.cpp:766-769) so its luma lands on the dots it came from: an
//      isolated lit run's 50 % points fall within half a dot of the dot
//      stream's edges in every sub-mode (measured 2026-12-05: Monitor and
//      Idealized 0.37-0.38 dot early, TV 0.09-0.10; with no lead they were
//      1.6 and 1.9 dots late). The black-and-white columns: the Monitor's
//      raw dot where it stands, the TV's y1 table on the same history.

#include "AppleWinNtsc.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace {

using pom2::AppleWinNtsc;
using Sub = AppleWinNtsc::SubMode;

int g_failures = 0;
void check(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++g_failures; }
}

// FNV-1a over each entry's four bytes, low byte first (R, G, B, A), so the
// value does not depend on the host's byte order.
uint32_t fnv1a(const uint32_t* t, int n)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < 4; ++k) {
            h ^= (t[i] >> (8 * k)) & 0xFFu;
            h *= 16777619u;
        }
    return h;
}

void testTables()
{
    struct Pin { const char* name; const uint32_t* table; int n; uint32_t fnv; };
    const Pin pins[] = {
        {"AppleWin g_aHueMonitor",    AppleWinNtsc::colourTable(Sub::Monitor),   4 * 4096, 0xd44cff2eu},
        {"AppleWin g_aHueColorTV",    AppleWinNtsc::colourTable(Sub::Tv),        4 * 4096, 0x27ec8e16u},
        {"AppleWin g_aBnWMonitor",    AppleWinNtsc::bnwTable(Sub::Monitor),      4096,     0x60531dc5u},
        {"AppleWin g_aBnwColorTV",    AppleWinNtsc::bnwTable(Sub::Tv),           4096,     0x2b104238u},
        {"POM2 Idealized (own)",      AppleWinNtsc::colourTable(Sub::Idealized), 4 * 4096, 0x5a6b6a4fu},
    };
    for (const Pin& p : pins) {
        const uint32_t h = fnv1a(p.table, p.n);
        std::printf("  %-26s FNV-1a %08x (pinned %08x)\n", p.name, h, p.fnv);
        check(h == p.fnv, p.name);
    }
    // The black-and-white Monitor table is the newest bit and nothing else.
    const uint32_t* bm = AppleWinNtsc::bnwTable(Sub::Monitor);
    for (int s = 0; s < 4096; ++s)
        check(bm[s] == ((s & 1) ? 0xFFFFFFFFu : 0xFF000000u), "g_aBnWMonitor is the raw bit");
}

double luma(uint32_t p)
{
    return (0.299 * (p & 0xFFu) + 0.587 * ((p >> 8) & 0xFFu) + 0.114 * ((p >> 16) & 0xFFu)) / 255.0;
}

// The 50 % crossings of a lit run [a, b) on black, interpolated between
// pixel centres. The dot stream's own are at a - 0.5 and b - 0.5.
void crossings(const std::vector<uint32_t>& o, int a, int b, double& rise, double& fall)
{
    double peak = 0;
    for (int x = a + 10; x < b - 10; ++x) peak = std::max(peak, luma(o[static_cast<size_t>(x)]));
    const double h = 0.5 * peak;
    rise = fall = -100;
    for (int x = a - 10; x < b; ++x) {
        const double l0 = luma(o[static_cast<size_t>(x)]), l1 = luma(o[static_cast<size_t>(x + 1)]);
        if (l0 < h && l1 >= h) { rise = x + (h - l0) / (l1 - l0); break; }
    }
    for (int x = b - 10; x < b + 10; ++x) {
        const double l0 = luma(o[static_cast<size_t>(x)]), l1 = luma(o[static_cast<size_t>(x + 1)]);
        if (l0 >= h && l1 < h) { fall = x + (l0 - h) / (l0 - l1); break; }
    }
}

void testPlacement()
{
    constexpr int kW = 560;
    const struct { Sub m; const char* name; } subs[] = {
        {Sub::Monitor, "Monitor"}, {Sub::Tv, "Tv"}, {Sub::Idealized, "Idealized"}};
    for (const auto& s : subs)
        for (int phase = 0; phase < 2; ++phase)        // 7 MHz and 14 MHz modes
            for (int a = 200; a < 204; ++a) {           // every subcarrier phase
                const int b = a + 60;
                std::vector<uint8_t> sig(kW, 0);
                std::fill(sig.begin() + a, sig.begin() + b, uint8_t{0xFF});
                std::vector<uint32_t> out(kW);
                AppleWinNtsc::renderLine(sig.data(), out.data(), kW, s.m, phase);
                double rise = 0, fall = 0;
                crossings(out, a, b, rise, fall);
                if (a == 200)
                    std::printf("  %-9s phase %d: 50 %% points %+.2f / %+.2f dot from the stream's\n",
                                s.name, phase, rise - (a - 0.5), fall - (b - 0.5));
                check(std::fabs(rise - (a - 0.5)) <= 0.5, "rising edge on the dot stream's");
                check(std::fabs(fall - (b - 0.5)) <= 0.5, "falling edge on the dot stream's");
            }

    // The last column's tail is decoded (two samples past the line's end,
    // both 0): a run that ends at the line's end comes down inside it.
    {
        std::vector<uint8_t> sig(kW, 0);
        std::fill(sig.begin() + 540, sig.end(), uint8_t{0xFF});
        std::vector<uint32_t> out(kW);
        AppleWinNtsc::renderLine(sig.data(), out.data(), kW, Sub::Tv);
        check(luma(out[kW - 1]) < luma(out[kW - 6]), "the line's last dots carry the tail");
    }

    // A column with no colour: Monitor (and Idealized) the raw dot where it
    // stands, no lead; TV the y1 table on the history ending kLead later.
    {
        std::vector<uint8_t> sig(kW, 0);
        for (int x = 0; x < kW; ++x) sig[static_cast<size_t>(x)] = ((x * 7) % 11 < 4) ? 0xFF : 0x00;
        const uint64_t cols = (uint64_t{1} << 10) | (uint64_t{1} << 11);   // byte columns 10, 11
        for (Sub m : {Sub::Monitor, Sub::Idealized}) {
            std::vector<uint32_t> out(kW);
            AppleWinNtsc::renderLine(sig.data(), out.data(), kW, m, 0, cols);
            for (int x = 140; x < 168; ++x)
                check(out[static_cast<size_t>(x)] == (sig[static_cast<size_t>(x)] ? 0xFFFFFFFFu : 0xFF000000u),
                      "Monitor: a no-colour column is the raw dot");
        }
        std::vector<uint32_t> tv(kW);
        AppleWinNtsc::renderLine(sig.data(), tv.data(), kW, Sub::Tv, 0, cols);
        const uint32_t* bt = AppleWinNtsc::bnwTable(Sub::Tv);
        bool soft = false;
        for (int x = 140; x < 168; ++x) {
            uint32_t hist = 0;
            for (int n = 0; n <= x + AppleWinNtsc::kLead; ++n)
                hist = ((hist << 1) | (sig[static_cast<size_t>(n)] ? 1u : 0u)) & 0x0FFFu;
            check(tv[static_cast<size_t>(x)] == bt[hist], "TV: a no-colour column is the y1 table");
            const uint32_t v = tv[static_cast<size_t>(x)] & 0xFFu;
            soft = soft || (v != 0 && v != 0xFF);
            check((tv[static_cast<size_t>(x)] & 0xFFu) == ((tv[static_cast<size_t>(x)] >> 8) & 0xFFu),
                  "TV: a no-colour column is grey");
        }
        check(soft, "TV: a no-colour column is soft (levels between black and white)");
    }
}

}  // namespace

int main()
{
    std::printf("applewin_ntsc_tables:\n");
    testTables();
    testPlacement();
    if (g_failures) {
        std::printf("applewin_ntsc_tables: %d FAILED\n", g_failures);
        return 1;
    }
    std::printf("applewin_ntsc_tables OK\n");
    return 0;
}
