// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace pom2::vidhd
{
inline void renderShrRow(uint8_t scb, const uint8_t* pal, const uint8_t* src, unsigned byteCount,
                         uint32_t* row)
{
    const auto color = [pal](int idx) {
        return 0xff000000u | ((pal[idx * 2] & 15u) * 17u << 16) | ((pal[idx * 2] >> 4) * 17u << 8) |
               ((pal[idx * 2 + 1] & 15u) * 17u);
    };
    if (!(scb & 0x80)) {
        // 320 mode (pom2gs VGC.cpp drawShrLine): high nibble first, each
        // dot doubled. Colour fill (SCB bit 5): index 0 repeats the
        // previous dot's colour. [B] Apple IIgs Hardware Reference 2nd ed.,
        // Color Fill (text layer): a first pixel value of 0 gives "an
        // undetermined color". The colour a fill line STARTS from is the
        // IIgs VGC's — the table is [D] MAME apple2video.cpp:1069-1077
        // @ mame0289, relaying
        // "hardware testing by John Brooks" (unpublished, not seen) —
        // `fillmode_init[scb & 0x1f]` (SCB bits 0-4: the palette and the
        // reserved bit 4) — entry 2 for palette 0 with bit 4 clear, else
        // entry n of palette n. Brooks also wrote the VidHD's firmware; no
        // VidHD capture exists, so this assumes the card follows the VGC.
        static constexpr uint8_t kFillInit[32] = {
            2, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF,
            0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0xA, 0xB, 0xC, 0xD, 0xE, 0xF,
        };
        const bool fill = (scb & 0x20) != 0;
        uint32_t last = color(kFillInit[scb & 0x1F]);
        for (unsigned b = 0; b < byteCount; ++b) {
            const uint8_t v = src[b];
            for (int half = 0; half < 2; ++half) {
                const int idx = half ? (v & 0x0F) : (v >> 4);
                const uint32_t c = (fill && idx == 0) ? last : color(idx);
                last = c;
                row[b * 4 + half * 2] = c;
                row[b * 4 + half * 2 + 1] = c;
            }
        }
    } else {
        // 640 mode: four 2-bit dots, MSB pair first, each column of four
        // from its own palette quarter: 8, 12, 0, 4 ([B] Apple IIgs
        // Hardware Reference p. 96; [D] AppleWin VidHD.cpp:152-168
        // @ d3c98bae agrees, MAME apple2video.cpp @ e1479b7a does not).
        static constexpr int kOff[4] = {8, 12, 0, 4};
        for (unsigned b = 0; b < byteCount; ++b) {
            const uint8_t v = src[b];
            for (int d = 0; d < 4; ++d)
                row[b * 4 + d] = color(kOff[d] + ((v >> ((3 - d) * 2)) & 0x03));
        }
    }
}
inline void renderShrPage(const uint8_t* page, uint32_t* pixels)
{
    for (unsigned y = 0; y < 200; ++y) {
        const auto control = page[0x7d00 + y];
        renderShrRow(control, page + 0x7e00 + (control & 15) * 32, page + y * 160, 160, pixels + y * 640);
    }
}
} // namespace pom2::vidhd
