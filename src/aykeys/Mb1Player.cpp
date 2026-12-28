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


#include "aykeys/Mb1Player.h"

#include <algorithm>
#include <cstring>

namespace aykeys {

namespace {

constexpr std::size_t kHeaderBytes = 8;
constexpr std::size_t kMaxBytes = 4096;      // the player's buffer ([C] music.c LIMIT)
constexpr int kSilent = 15;                  // attenuation that hides every volume
constexpr int kFadeFrames = 3;

// [C] ay_notes.inc: the AY periods of C2 to B6 at 1 022 727 Hz.
constexpr uint16_t kNotes[60] = {
    977, 922, 871, 822, 776, 732, 691, 652, 616, 581, 548, 518,
    489, 461, 435, 411, 388, 366, 346, 326, 308, 291, 274, 259,
    244, 231, 218, 205, 194, 183, 173, 163, 154, 145, 137, 129,
    122, 115, 109, 103,  97,  92,  86,  82,  77,  73,  69,  65,
     61,  58,  54,  51,  48,  46,  43,  41,  38,  36,  34,  32,
};

/// Every packet, its operand, and the end mark as the last byte.
bool validPackets(const uint8_t* d, std::size_t n, std::string& error)
{
    std::size_t p = kHeaderBytes;
    const auto bad = [&](const char* what) {
        error = std::string("MB1: ") + what + " at offset " + std::to_string(p - 1);
        return false;
    };
    while (p < n) {
        const uint8_t c = d[p++];
        if (c == 0) return bad("a wait of 0");
        if (c < 0x80 || c == 0xF0) continue;
        if (c == 0xE0) return p == n || bad("data after the end mark");
        const int kind = c & 0xF0;
        if (kind > 0xB0 || (c & 0x0F) > 5) return bad("an unknown packet");
        if (kind == 0x90) continue;
        if (p == n) return bad("a cut packet");
        const uint8_t x = d[p++];
        if ((kind == 0x80 && x >= 60) || (kind == 0xA0 && x > 15) || (kind == 0xB0 && x > 31))
            return bad("a value out of range");
    }
    error = "MB1: no end mark, the file is cut";
    return false;
}

}  // namespace

bool looksLikeMb1(const uint8_t* d, std::size_t n)
{
    return d && n > kHeaderBytes && std::memcmp(d, "MB1", 3) == 0;
}

bool renderMb1(const uint8_t* d, std::size_t n, AyTimeline& out, std::string& error)
{
    if (!looksLikeMb1(d, n)) { error = "no \"MB1\" signature"; return false; }
    if (n > kMaxBytes) { error = "MB1: longer than the 4096 bytes its player reads"; return false; }
    if (!validPackets(d, n, error)) return false;

    out = AyTimeline{};
    out.format      = "MB1";
    out.clockHz     = 1022727.0;
    out.clockSource = ClockSource::Convention;
    out.clockName   = knownClockName(out.clockHz);
    out.clockOrigin = "no clock in an MB1: written for a Mockingboard";
    out.tickRate    = 50;
    out.chips       = 2;

    uint8_t regs[2][14] = {}, prev[2][14] = {};
    regs[0][7] = regs[1][7] = 0x38;              // tones on, noise off
    int volume[6], amplitude[6] = {};
    std::fill(volume, volume + 6, 12);
    int attenuation = kSilent, fade = -1, step = 1;   // fade: -1 in, +1 out, 0 none

    std::size_t p = kHeaderBytes;
    int wait = 1;
    uint32_t frame = 0;
    for (bool playing = true; playing; ++frame) {
        if (fade && !--step) {
            step = kFadeFrames;
            const int next = attenuation + fade;
            if (next < 0 || next > kSilent) fade = 0;
            else attenuation = next;
        }
        if (!--wait) {
            for (;;) {                           // up to the next wait or the end
                const uint8_t c = d[p++];
                if (c < 0x80) { wait = c; break; }
                if (c == 0xE0) { playing = false; break; }
                if (c == 0xF0) { fade = 1; step = 1; continue; }
                const int v = c & 0x0F, ch = v % 3;
                uint8_t* r = regs[v / 3];
                const int tone = 1 << ch, noise = tone << 3;
                if ((c & 0xF0) == 0x90) { amplitude[v] = 0; continue; }
                const uint8_t x = d[p++];
                if ((c & 0xF0) == 0xA0) { volume[v] = amplitude[v] = x; continue; }
                if ((c & 0xF0) == 0x80) {
                    r[ch * 2]     = static_cast<uint8_t>(kNotes[x] & 0xFF);
                    r[ch * 2 + 1] = static_cast<uint8_t>(kNotes[x] >> 8);
                    r[7] = static_cast<uint8_t>((r[7] & ~tone) | noise);
                } else {
                    r[6] = x;
                    r[7] = static_cast<uint8_t>((r[7] | tone) & ~noise);
                }
                amplitude[v] = volume[v];
            }
            if (!playing) break;
        }
        for (int v = 0; v < 6; ++v)
            regs[v / 3][8 + v % 3] = static_cast<uint8_t>(std::max(amplitude[v] - attenuation, 0));
        for (uint8_t chip = 0; chip < 2; ++chip)
            appendFrame(out, frame, chip, regs[chip], false, prev[chip], frame == 0);
    }
    out.lengthTicks = frame;
    return true;
}

}  // namespace aykeys
