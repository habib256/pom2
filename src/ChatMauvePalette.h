// POM2 — GPL-3.0-or-later
#pragma once
#include <cstdint>

namespace pom2::video {
// The sixteen lo-res colours of the RGB cards, indexed by the colour number
// (lo-res nibble, or a double hi-res cell): no chroma decoding involved. NTSC
// composite collapses indices 5 and 10 onto the same grey; these cards show two
// distinct greys (5 the brighter, 10 the darker) — *that* is the trademark.
// Two tables: the Féline and the RVB Graph from their resistors, the others from
// a capture. Apple2Display::chatMauvePalette() picks.
//
// The Féline and the RVB Graph. [A] Both cards' board photos show the resistors
// of the patent (Féline: apple2.org.za, Apple II Documentation Project /
// Interface Cards / Apple IIe / Le chat mauve Feline / Photos, Front and Back;
// RVB Graph: plan § 3.6). [F] On the Féline, taken: the LCM-1 chip drives high
// and low hard. Settled by: a scope on pins 4-6 of its Péritel plug.
// [B] FR 2 509 560 Fig. 5 — the RVB Graph's patent (two independent
// readings, 2026-11-28): the 4-bit colour code M1-M4 through a 74LS244 into
// a resistor network per channel — M1: R 470 Ω, B 1 kΩ; M2: B 620 Ω; M3:
// G 560 Ω, B 1k5; M4: R 620 Ω, G 820 Ω — into the Péritel's 75 Ω. These are
// the relative levels (white = 1 per channel), with [F] assumptions: TTL
// high ≈ 3.4 V (the ratios do not depend on it) and the CRT's own gamma left
// to the CRT stage. (The "620" is read 620, not 680: its middle glyph is the
// "820"'s, and no 880 Ω part exists. [A] The colour bands on a real board's
// photo give the same eight values: plan § 3.6.)
// The drivers are a 74LS244's totem-pole outputs, so an OFF bit sinks to
// ground and the level is proportional to the conductances switched on. The production board
// adds three 1 kΩ trim pots (manual p. 7: "jusqu'à ce que le texte
// apparaisse blanc") — the per-channel gain is the user's. Settled by: a
// capture of a real card's output. ABGR, like kLoResPalette.
// Each level is 255 x (the conductances switched on) / (all of the gun's),
// rounded once: R 145 / 110, G 152 / 103, B 78 / 125 / 52. Until 2026-12-04
// twelve entries were one or two counts off that sum and the blue did not
// add up (B of 1 plus B of 2 was 201, B of 3 was 204).
inline constexpr uint32_t kChatMauveDacPalette[16] = {
    0xFF000000, //  0 Black       rgb(  0,   0,   0)
    0xFF4E0091, //  1 Magenta     rgb(145,   0,  78)
    0xFF7D0000, //  2 Dark blue   rgb(  0,   0, 125)
    0xFFCB0091, //  3 Violet      rgb(145,   0, 203)
    0xFF349800, //  4 Dark green  rgb(  0, 152,  52)
    0xFF829891, //  5 Grey 1      rgb(145, 152, 130)
    0xFFB19800, //  6 Blue        rgb(  0, 152, 177)
    0xFFFF9891, //  7 Light blue  rgb(145, 152, 255)
    0xFF00676E, //  8 Brown       rgb(110, 103,   0)
    0xFF4E67FF, //  9 Orange      rgb(255, 103,  78)
    0xFF7D676E, // 10 Grey 2      rgb(110, 103, 125)
    0xFFCB67FF, // 11 Pink        rgb(255, 103, 203)
    0xFF34FF6E, // 12 Light green rgb(110, 255,  52)
    0xFF82FFFF, // 13 Yellow      rgb(255, 255, 130)
    0xFFB1FF6E, // 14 Aqua        rgb(110, 255, 177)
    0xFFFFFFFF, // 15 White       rgb(255, 255, 255)
};

// The //c adapter, the Eve and the Video-7: [D] AppleWin
// `RGBMonitor.cpp::PaletteRGB_Feline` @ 3e8054b462, "extracted from a
// white-balanced RGB video capture". It is the table above seen through one fixed
// colour matrix (BT.601 coded, BT.709 decoded; computed: 1.03 counts RMS, against
// 6.9 with gain and offset alone): codes 1 and 3 have green in it, and no
// resistor can put green there. The Féline used it until 2026-12-25. It stays
// for the cards whose own network is not established: [F] the captured unit was
// most likely a //c adapter (AppleWin PR #837, "the output of my IIc in RGB"),
// whose board nobody has shown; the Eve's photo shows the same resistor values,
// wiring not traced. Settled by: that board, those traces.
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
