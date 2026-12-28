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


#include "aykeys/ElectricDuet.h"

#include <algorithm>
#include <cctype>

namespace aykeys {

namespace {

constexpr double      kBusHz        = 1022727.0;
constexpr uint32_t    kTickRate     = 44100;
constexpr unsigned    kLoopCycles   = 73;
constexpr unsigned    kUnitCycles   = 256 * kLoopCycles;
/// A song had to fit in a 48 KB machine beside its player.
constexpr std::size_t kMaxBytes     = 48 * 1024;

/// Offset of the end record, or `n` when there is none.
std::size_t endRecord(const uint8_t* d, std::size_t n)
{
    std::size_t p = 0;
    while (p + 3 <= n && d[p]) p += 3;
    return p + 3 <= n ? p : n;
}

}  // namespace

bool isElectricDuetName(const std::string& name)
{
    std::string s = name;
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    const auto ends = [&](const std::string& tail) {
        return s.size() > tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
    };
    return ends(".ed") || ends("#d5d0e7");
}

bool looksLikeElectricDuet(const uint8_t* d, std::size_t n)
{
    if (!d || n < 6 || n > kMaxBytes) return false;
    const std::size_t end = endRecord(d, n);
    if (end == n || !std::all_of(d + end + 3, d + n, [](uint8_t b) { return b == 0; })) return false;
    for (std::size_t p = 0; p < end; p += 3)
        if (d[p] > 1) return true;
    return false;
}

bool renderElectricDuet(const uint8_t* d, std::size_t n, AyTimeline& out, std::string& error)
{
    if (!looksLikeElectricDuet(d, n)) {
        error = "not an Electric Duet song, or a cut one";
        return false;
    }
    out = AyTimeline{};
    out.format      = "Electric Duet";
    out.clockHz     = kBusHz;
    out.clockSource = ClockSource::Convention;
    out.clockName   = knownClockName(kBusHz);
    out.clockOrigin = "a speaker tune, timed by the Apple II's own clock";
    out.tickRate    = kTickRate;
    out.chips       = 1;
    out.notes.push_back("Written for the speaker: the AY plays the same notes with square waves, "
                        "not the original's narrow pulses");

    uint64_t units = 0;
    // From the absolute unit, never by adding rounded steps: no drift.
    const auto tick = [&] {
        return static_cast<uint32_t>(static_cast<double>(units) * kUnitCycles * kTickRate / kBusHz + 0.5);
    };
    uint8_t regs[14] = {}, prev[14] = {};
    regs[7] = 0x3C;                              // tones A and B, nothing else
    bool first = true;
    for (std::size_t p = 0; d[p]; p += 3) {
        if (d[p] == 1) continue;                 // pulse shapes: none on an AY
        for (int v = 0; v < 2; ++v) {
            const unsigned pitch = d[p + 1 + static_cast<std::size_t>(v)];
            const unsigned tp = pitch * kLoopCycles / 16;
            regs[8 + v] = pitch ? 15 : 0;
            if (!pitch) continue;                // a rest keeps the last period
            regs[v * 2]     = static_cast<uint8_t>(tp & 0xFF);
            regs[v * 2 + 1] = static_cast<uint8_t>(tp >> 8);
        }
        appendFrame(out, tick(), 0, regs, false, prev, first);
        first = false;
        units += d[p];
    }
    out.lengthTicks = tick();
    return true;
}

}  // namespace aykeys
