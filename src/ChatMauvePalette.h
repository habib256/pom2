// POM2 — GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace pom2::video {
// Le Chat Mauve / Video-7 lo-res palette. Lo-res is where the
// "two distinct grays" Chat Mauve trademark actually shows up on
// standard Apple II — because lo-res indexes its 16 colours directly
// from a 4-bit nibble in screen RAM, no chroma decoding involved. NTSC
// composite collapses indices 5 and 10 onto the same grey because
// their phase signatures cancel through the chroma filter, but the
// Chat Mauve digital RGB decoder produces two visibly distinct tinted
// grays (5 = olive-ish, 10 = mauve-ish) — *that* is the trademark.
//
// [D] AppleWin `RGBMonitor.cpp::PaletteRGB_Feline` @ 3e8054b462 — values
// identical, re-checked 2026-11-06 (the commit `ec3b03c` cited here before
// does not exist in AppleWin's history). "Feline" = the Le Chat Mauve
// Féline board. AppleWin's own comment on the table: "extracted from a
// white-balanced RGB video capture" — a capture of a real card, but one
// POM2 has not seen, so the grade stays D, not A. Settled by: a capture of
// a Féline on POM2's side. MAME has no separate Chat Mauve palette (its Video-7 RGB
// mode reuses the standard `apple2_palette[]`, which collapses the two
// grays); we follow AppleWin instead because the whole point of
// modelling Le Chat Mauve is the two-grays trademark.
//
// [B] Support, inferred: the capture lies within 11.5 / 14.8 / 4.6 counts RMS
// (R / G / B, computed) of the resistor adder in the RVB Graph's patent
// (FR 2 509 560, Apple2Display::kRvbGraphPalette) — probably the same kind.
//
// [F] The Video-7 variant borrows this table: a stand-in, that card has no
// palette of its own. It sends four digital lines and the monitor makes the
// colours: [B] US 4,631,692 (Google text), the sixteen colours are
// "programmed" by the monitor's manufacturer; [B] AppleColor Monitor 100
// User's Manual, Specifications B.4 (text layer), "16 color semi-analog
// input". Settled by: a photograph, or the input circuit, of a Monitor 100.
//
// Stored as ABGR-in-uint32 (R = lowest byte) to match `kLoResPalette`.
inline constexpr uint32_t kChatMauveLoResPalette[16] = {
    0xFF000000, //  0 Black
    0xFF4C12AC, //  1 Deep Red       rgb(0xac, 0x12, 0x4c)
    0xFF830700, //  2 Dark Blue      rgb(0x00, 0x07, 0x83)
    0xFFD11AAA, //  3 Magenta        rgb(0xaa, 0x1a, 0xd1)
    0xFF2F8300, //  4 Dark Green     rgb(0x00, 0x83, 0x2f)
    0xFF7E979F, //  5 Grey 1         rgb(0x9f, 0x97, 0x7e) ← "gris 1" (Eve manual), olive tint; the BRIGHTER of the two
    0xFFB58A00, //  6 Medium Blue    rgb(0x00, 0x8a, 0xb5)
    0xFFFF9E9F, //  7 Light Blue     rgb(0x9f, 0x9e, 0xff)
    0xFF005F7A, //  8 Brown          rgb(0x7a, 0x5f, 0x00)
    0xFF4772FF, //  9 Orange         rgb(0xff, 0x72, 0x47)
    0xFF7F6878, // 10 Grey 2         rgb(0x78, 0x68, 0x7f) ← "gris 2", mauve tint; the darker one
    0xFFCF7AFF, // 11 Pink           rgb(0xff, 0x7a, 0xcf)
    0xFF2CE66F, // 12 Light Green    rgb(0x6f, 0xe6, 0x2c)
    0xFF7BF6FF, // 13 Yellow         rgb(0xff, 0xf6, 0x7b)
    0xFFB2EE6C, // 14 Aquamarine     rgb(0x6c, 0xee, 0xb2)
    0xFFFFFFFF, // 15 White
};
// Two aligned dots select a colour within the HGR byte's high-bit bank.
inline constexpr uint8_t hgrPaletteIndex[2][4] = {{0, 3, 12, 15}, {0, 6, 9, 15}};
} // namespace pom2::video
