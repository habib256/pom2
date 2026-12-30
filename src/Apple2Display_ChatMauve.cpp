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

// Apple2Display_ChatMauve.cpp — the Le Chat Mauve / Video-7 painters, split
// out of Apple2Display.cpp (file-size ratchet): the LCM HGR rule and the
// Eve's SPEC variants, the Video-7's own HGR rule, the fg/bg HGR of the
// Video-7 (F/B) and the Eve (CP280), the Eve's COL280A/B, and the TXTGREEN pass. The DHGR paths
// (COL140 / BW560 / mixed / 160) stay in renderDhgr, which owns the 560-dot
// stream. Rules and sources: docs/chatmauve_plan.md; the routing that
// selects these is renderInternalBandImpl in Apple2Display.cpp.

#include "Apple2Display.h"
#include "ChatMauvePalette.h"
#include "Apple2Display_Internal.h"
#include "Apple2VideoDecode.h"
#include "LeChatMauveCard.h"
#include "Memory.h"

#include <algorithm>
#include <array>
#include <cstdint>

using namespace pom2::a2disp;

// Le Chat Mauve (the Video-7 has renderHiResVideo7) — 6-color HGR palette, applied
// per-pixel-pair with the byte's MSB selecting the bank. ABGR-in-uint32
// (R lowest byte) to match `kLoResPalette`.
//
// On STANDARD HGR (no DHGR), real Chat Mauve hardware reads the
// motherboard's digital pre-modulation video signals and decodes them
// directly into RGB — bypassing the NTSC modulator entirely. [B] The
// Féline and the Eve take them from the aux slot (they plug into slot 3
// and the aux slot at once: Féline manual p. 8; Apple IIe TRM Table 7-21),
// the //c adapter from the DB-15 (Apple IIc TRM Table 11-17); only the RVB
// Graph is a plain slot card. What this means concretely ([A] fenarinarsa,
// //c adapter and a Féline, AppleWin #764 and PR #837; [D] AppleWin
// RGBMonitor.cpp @ 7fd7fd7c):
//
//   - The MSB ("high bit") of each byte is a **palette bank flag**, NOT
//     a half-dot delay. Real Chat Mauve does NOT shift pixels by ½ dot;
//     that shift is purely an NTSC artefact mechanism Wozniak co-opted
//     to access the orange/blue half of the wheel via composite phase.
//   - A clean RGB decoder doesn't double bits to 14 sub-pixels per byte
//     either — it processes the raw 7-bit-per-byte stream directly.
//   - Color comes from **pairs of consecutive bits**. With the byte's
//     MSB selecting the bank:
//          MSB=0:  00→black  01→VIOLET  10→GREEN   11→white
//          MSB=1:  00→black  01→BLUE    10→ORANGE  11→white
//     6 distinct colours total — same as NTSC HGR on a colour TV, but
//     emitted cleanly with no inter-byte fringing and crisp edges
//     because the MSB transition is instantaneous, not phase-encoded.
//
// The 16-color palette with two distinct grays (the famous Chat Mauve /
// French Touch trademark) ONLY applies in DHGR mode (4-bit windows over
// the aux+main interleaved stream) — that path IS modelled, in renderDhgr()
// (the rmode 0/1/2/3 Video-7 decode against the card's palette, chatMauvePalette():
// kChatMauveDacPalette or kChatMauveLoResPalette, ChatMauvePalette.h); this
// HGR table is the standard-HGR (non-DHGR) 6-colour decode only.
// $5 / $A are greys only as 4-bit codes (lo-res, DHGR). On standard HGR
// alternating dots are VIOLET / GREEN (or BLUE / ORANGE with MSB=1), under
// Chat Mauve as on composite.
//
// Single HGR under a Le Chat Mauve card — docs/chatmauve_plan.md § 3.2.
// [A] fenarinarsa, every bit combination on the //c adapter
// (AppleWin #764, 2020-02-24) and a Féline (PR #837); [D] pixel for pixel
// AppleWin `RGBMonitor.cpp` `UpdateHiResRGBCell` @ 7fd7fd7c (pinned by
// chatmauve_dot_rules against a port of it). [B] The Eve's HRAPPLE: its
// PLA's fuse map (docs/Chat_Mauve_eve_PLA.jed, T10-T27; pin roles inferred,
// plan § 3.5.1) gives the same rule on every dot, mixed bit 7 included.
//
//   1. The 280 dots of a line are 140 CELLS of 2 bits, aligned to the line
//      (a cell straddles every other byte boundary). `01` → colour 1, `10`
//      → colour 2; the bank (violet/green vs blue/orange) is bit 7 of the
//      byte the DOT lives in — not the byte the cell started in. [B] Eve
//      PLA: I6 / I7, the dot's own two 14 MHz samples, pick the bank. [D]
//      AppleWin the same, for the Féline.
//   2. Each dot is judged with its two neighbours (the dot before the first
//      and after the last are 0): `010` or `101` → the dot takes its cell's
//      colour; anything else → white if 1, black if 0.
//
// No half-dot shift, no fringing, no NTSC: runs of 1s are white at the full
// 280-dot sharpness. Each HGR dot becomes 2 dots of `frame80`.
//
// The Eve's switches ([B] table IX-1 p. 118, manual IV-3.1) each change the
// rule on their own (LeChatMauveCard::eveHgrRules):
//   HR1  «pts noirs/fond blanc»: the unlit dot of `11011` → black (HRSPEC1);
//   HR2  «pts blancs/fond noir»: the lit dot of `00100` → white (HRSPEC2 is
//        HR1 + HR2);
//   HR3  HRDASH, «les surfaces de couleur … apparaissent pointillées
//        horizontalement»: every unlit dot → black, the lit ones keep their
//        colour;
//   HR2 + HR3 without HR1 is HRBW: everything → its own bit (the `Mono`
//        path, shared with the Féline's AN3-off state).
// [B] Eve PLA fuse map + board photos (roles inferred, wiring partly
// traced, plan § 3.5.1): T16-T27 colour the gap if I5 (= /HR3), unless
// I10·I11·I15 (far dots lit, HR1); T28 whitens I7 with I1, I2, I10 and I11
// dark (HR2). An alternating run stays coloured under HR1 and HR2.
void Apple2Display::renderHiResChatMauve80(Memory& mem,
                                           const Memory::DisplayState& state,
                                           int firstScanline,
                                           int lastScanline,
                                           LeChatMauveCard::HgrMode hm)
{
    using HgrMode = LeChatMauveCard::HgrMode;
    if (hm == HgrMode::RvbGraph) {
        renderHiResRvbGraph(mem, state, firstScanline, lastScanline);
        return;
    }
    if (hm == HgrMode::ArtifactRuns) {
        renderHiResVideo7(mem, state, firstScanline, lastScanline);
        return;
    }
    if (hm == HgrMode::Blank) {
        for (int y = firstScanline; y < lastScanline; ++y)
            std::fill_n(frame80.data() + static_cast<size_t>(y) * kWidth80, kWidth80, 0xFF000000u);
        return;
    }
    // Single hi-res displays MAIN page 1/2; aux HGR is only shown via DHGR.
    const uint8_t* ram = mem.data();

    const bool monochrome = (hm == HgrMode::Mono);
    const LeChatMauveCard::EveHgrRules eve =
        chatMauve ? chatMauve->eveHgrRules() : LeChatMauveCard::EveHgrRules{};

    uint8_t  pixels[kWidth + 4];   // 280 raw HGR bits, 2 zero guards each side
    uint8_t  msbHigh[40];          // per-byte palette-bank flag
    pixels[0] = pixels[1] = pixels[kWidth + 2] = pixels[kWidth + 3] = 0;
    uint8_t* px = pixels + 2;

    for (int y = firstScanline; y < lastScanline; ++y) {
        const uint16_t rowAddr = hgrRowAddress(y, videoHgrPage2(state));

        for (int col = 0; col < 40; ++col) {
            const uint8_t b = ram[rowAddr + col];
            msbHigh[col] = static_cast<uint8_t>((b >> 7) & 1u);
            for (int k = 0; k < 7; ++k)
                px[col * 7 + k] = static_cast<uint8_t>((b >> k) & 1u);
        }

        uint32_t* outRow = frame80.data() + static_cast<size_t>(y) * kWidth80;
        if (monochrome) {
            for (int x = 0; x < kWidth; ++x) {
                const uint32_t c = px[x] ? 0xFFFFFFFFu : 0xFF000000u;
                outRow[x * 2 + 0] = c;
                outRow[x * 2 + 1] = c;
            }
            continue;
        }
        for (int i = 0; i < kWidth; ++i) {
            const int l = px[i - 1], ctr = px[i], r = px[i + 1];
            const bool lone1 = ( ctr && !l && !r);      // 010
            const bool lone0 = (!ctr &&  l &&  r);      // 101
            bool colour = lone1 || lone0;
            if (lone0 && eve.dash) colour = false;
            if (lone0 && eve.whiteBg && px[i - 2] && px[i + 2]) colour = false;    // 11011
            if (lone1 && eve.blackBg && !px[i - 2] && !px[i + 2]) colour = false;  // 00100
            uint32_t rgb;
            if (colour) {
                const int      pair = i & ~1;
                const unsigned code = px[pair] | (px[pair + 1] << 1);
                rgb = chatMauvePalette()[
                    pom2::video::hgrPaletteIndex[msbHigh[i / 7]][code]];
            } else {
                rgb = ctr ? 0xFFFFFFFFu : 0xFF000000u;
            }
            outRow[i * 2 + 0] = rgb;
            outRow[i * 2 + 1] = rgb;
        }
    }
}

// Single HGR under the Video-7, AN3 on (docs/chatmauve_plan.md § 3.1.2).
//
// [D] MAME apple2video.cpp:869-873 @ mame0289, `hgr_update` with an RGB
// monitor: the composite stream, half-dot delay of bit 7 included, through
// `artifact_color_lut[1]` — every run of equal dots takes one colour, seven
// dots looked at, so a lone lit HGR dot is about four 560-dots wide. MAME
// picked that table by eye on a film of the card (its comment names it).
// [A] The same film rules out the Féline's rule and fits this one better
// (three frames correlated, plan § 3.1.2). [A] A photo of a later card, the
// Enhancer IIe, contradicts the table: its white bars have coloured edges.
// [F] The table dot by dot, and bit 7 changes above all. Settled by: a sharp
// photo of an AppleColor Monitor 100 showing bytes 00-FF, alone and in pairs.
void Apple2Display::renderHiResVideo7(Memory& mem, const Memory::DisplayState& state,
                                      int firstScanline, int lastScanline)
{
    const uint32_t* palette = chatMauvePalette();
    for (int y = firstScanline; y < lastScanline; ++y) {
        uint16_t words[40];
        pom2::a2v::buildHgrWordRow(mem.data(), hgrRowAddress(y, videoHgrPage2(state)), words);
        uint32_t* out = frame80.data() + static_cast<size_t>(y) * kWidth80;
        // Bit 3 of the window is the dot drawn: three before it, three after.
        uint32_t w = static_cast<uint32_t>(words[0]) << 3;
        for (int col = 0; col < 40; ++col) {
            if (col + 1 < 40) w |= static_cast<uint32_t>(words[col + 1]) << 17;
            for (int b = 0; b < 14; ++b, w >>= 1) {
                const unsigned x = static_cast<unsigned>(col * 14 + b);
                out[x] = palette[pom2::a2v::rotl4b(pom2::a2v::kArtifactColorLut[1][w & 0x7Fu], x)];
            }
        }
    }
}

// Single HGR under the RVB Graph — its Manuel de Référence, chapters III-IV
// (pp. 9-15), against the scan. A dot's POSITION is n = (column & 1) +
// 2 × bit 7 of its byte: 0 "violet" (even, bit 7 = 0), 1 "vert" (odd, 0),
// 2 "bleu" (even, 1), 3 "orange" (odd, 1).
//
//   - a lit dot with no lit neighbour is "isolé" → Cn of its own position;
//   - 2+ consecutive lit dots → Bn of the run's LEFTMOST dot ("si le premier
//     point à gauche est en colonne paire…", p. 15) — or, with S bit 1 set
//     (S = 2/3), each dot's own Cn: "La couleur B n'apparaît plus" (p. 13),
//     with the run's first bit 7 throughout (the video has no edge inside a
//     run to show another: [B] FR 2 509 560 Fig. 2, chip 8);
//   - an unlit dot is black with S bit 0 set (S = 1/3, "tout point
//     représenté en mémoire par un 0 apparaît noir"). With it clear, the
//     "traits horizontaux des couleurs C0, C1, C2, C3 sont continus" (p. 13):
//     a horizontal line in Cn is alternate 1s and 0s (p. 12). A single 0
//     between two lit dots takes the C colour of its LEFT neighbour's
//     position, even when that neighbour closes a run (11011 → B B C B B:
//     [B] FR 2 509 560 Fig. 2, the fill below), in the bit-7 bank of the
//     0's own byte. Two 0s or more stay black.
//   - U = 0 (registers ignored): the usual colours C = 3, 12, 6, 9 (the
//     values p. 10 calls "la façon habituelle") and every B = CT — "la
//     couleur des points usuellement blanc … est liée à la couleur
//     attribuée aux lignes de texte" (p. 13).
//
// Colours index the lo-res table, which is the manual's own (chapter II).
// No half-dot shift. Each HGR dot becomes 2 dots of `frame80`.
// Their levels: kChatMauveDacPalette (ChatMauvePalette.h).

const uint32_t* Apple2Display::chatMauvePalette() const
{
    using V = LeChatMauveCard::Variant;
    if (!chatMauve) return pom2::video::kChatMauveLoResPalette;
    const V v = chatMauve->variant();
    return v == V::Feline || v == V::RvbGraph ? pom2::video::kChatMauveDacPalette
                                              : pom2::video::kChatMauveLoResPalette;
}

void Apple2Display::renderHiResRvbGraph(Memory& mem, const Memory::DisplayState& state,
                                        int firstScanline, int lastScanline)
{
    const LeChatMauveCard::RvbGraphState& g = chatMauve->rvbGraph();
    uint32_t cRgb[4], bRgb[4];
    static constexpr uint8_t kUsual[4] = { 3, 12, 6, 9 };
    for (int n = 0; n < 4; ++n) {
        cRgb[n] = pom2::video::kChatMauveDacPalette[g.useRegs ? g.c[n] : kUsual[n]];
        bRgb[n] = pom2::video::kChatMauveDacPalette[g.useRegs ? g.b[n] : g.textColour];
    }
    const bool dotted   = (g.s & 1) != 0;
    const bool fourOnly = (g.s & 2) != 0;
    const uint32_t black = pom2::video::kChatMauveDacPalette[0];

    const uint8_t* ram = mem.data();
    uint8_t  pixels[kWidth + 2];   // 280 dots, one zero guard each side
    uint8_t  pos[kWidth + 2];      // n of each dot
    pixels[0] = pixels[kWidth + 1] = 0;
    pos[0] = pos[kWidth + 1] = 0;
    uint8_t* px = pixels + 1;
    uint8_t* np = pos + 1;

    for (int y = firstScanline; y < lastScanline; ++y) {
        const uint16_t rowAddr = hgrRowAddress(y, videoHgrPage2(state));
        for (int col = 0; col < 40; ++col) {
            const uint8_t b = ram[rowAddr + col];
            const uint8_t bank = static_cast<uint8_t>((b >> 6) & 2u);
            for (int k = 0; k < 7; ++k) {
                const int x = col * 7 + k;
                px[x] = static_cast<uint8_t>((b >> k) & 1u);
                np[x] = static_cast<uint8_t>(bank | (x & 1));
            }
        }

        uint32_t* outRow = frame80.data() + static_cast<size_t>(y) * kWidth80;
        int runStart = 0;
        for (int i = 0; i < kWidth; ++i) {
            uint32_t rgb = black;
            if (px[i]) {
                if (!px[i - 1]) runStart = i;
                if (!px[i - 1] && !px[i + 1]) rgb = cRgb[np[i]];
                // The bank is latched on a dot edge only (chip 8, enabled by
                // B2⊕B4): a run keeps its first dot's, the column its own.
                else if (fourOnly)            rgb = cRgb[(np[runStart] & 2) | (i & 1)];
                else                          rgb = bRgb[np[runStart]];
            } else if (!dotted && px[i - 1] && px[i + 1]) {
                // [B] FR 2 509 560 Fig. 2 (gate N2, chip 5's skipped load):
                // a single 0 before a lit dot repeats the LEFT neighbour's
                // sample, column phase included, even when it closes a run
                // (11011 → B B C B B). The bank is not held (chip 8): the
                // falling edge latches the 0's own byte's. Two 0s or more
                // stay black; S1 (dotted) turns the fill off.
                rgb = cRgb[(np[i] & 2) | (np[i - 1] & 1)];
            }
            outRow[i * 2 + 0] = rgb;
            outRow[i * 2 + 1] = rgb;
        }
    }
}

// Foreground/background HGR. Bitmap from MAIN $2000-$3FFF, one byte of
// colours per 7-dot block from AUX at the same address. Two cards, two
// nibble orders (see the header): Video-7 F/B hi = fg ([B] Video-7 64K RGB
// Interface Manual § 7.5 p. 36; [D] MAME `render_line_color_array` @
// e1479b7a); Eve CP280 hi = bg ([B] Eve manual
// VI-3). [D] AppleWin `UpdateHiResDuochromeCell` @ 7fd7fd7c is the Video-7
// order. Each HGR dot becomes 2 dots of `frame80`.
void Apple2Display::renderHgrDuochrome(Memory& mem,
                                       const Memory::DisplayState& state,
                                       int firstScanline, int lastScanline,
                                       bool auxHiIsForeground)
{
    const uint8_t* main_ = mem.data();
    const uint8_t* aux_  = auxRam ? auxRam : main_;

    for (int y = firstScanline; y < lastScanline; ++y) {
        const uint16_t rowAddr = hgrRowAddress(y, videoHgrPage2(state));
        uint32_t* outRow = frame80.data() + static_cast<size_t>(y) * kWidth80;

        for (int col = 0; col < 40; ++col) {
            const uint8_t  pix  = main_[rowAddr + col];
            const uint8_t  attr = aux_ [rowAddr + col];
            const uint32_t hi = pom2::video::kChatMauveLoResPalette[(attr >> 4) & 0x0Fu];
            const uint32_t lo = pom2::video::kChatMauveLoResPalette[ attr       & 0x0Fu];
            const uint32_t fg = auxHiIsForeground ? hi : lo;
            const uint32_t bg = auxHiIsForeground ? lo : hi;
            for (int b = 0; b < 7; ++b) {
                const uint32_t c = ((pix >> b) & 1u) ? fg : bg;
                outRow[col * 14 + 2 * b + 0] = c;
                outRow[col * 14 + 2 * b + 1] = c;
            }
        }
    }
}

// Eve COL280A / COL280B ([B] table IX-1 p. 118, manual VI-3 "point par
// point"): the same 560-dot stream as COL140 (aux byte then main byte, bit 0
// first) cut into 2-DOT cells instead of 4 — code = first dot + 2 × second
// dot — through a fixed palette of four: A = black, orange, green, white; B
// = black, light blue, pink, yellow ([B] the manual's colour lists, in code
// order). [C] Read off Purplesoft's `& PLOT` (rev B): `& COLOR= 9` (orange)
// writes (main $2A, aux $55) — the stream 1,0,1,0… = code 1 in every cell;
// `12` (green) writes ($55, $2A) = code 2; `15` writes ($7F, $7F) = code 3;
// in COL280B the same three codes come out of `& COLOR= 7`, `11`, `13`. Not
// "one bit from each bank per dot", which was the plan's assumption. Each
// cell = 2 frame80 dots.
void Apple2Display::renderDhgrCol280(Memory& mem, const Memory::DisplayState& state,
                                     int firstScanline, int lastScanline, bool paletteB)
{
    const uint8_t* main_ = mem.data();
    const uint8_t* aux_  = auxRam ? auxRam : main_;
    const uint32_t palA[4] = { pom2::video::kChatMauveLoResPalette[0], pom2::video::kChatMauveLoResPalette[9],
                               pom2::video::kChatMauveLoResPalette[12], pom2::video::kChatMauveLoResPalette[15] };
    const uint32_t palB[4] = { pom2::video::kChatMauveLoResPalette[0], pom2::video::kChatMauveLoResPalette[7],
                               pom2::video::kChatMauveLoResPalette[11], pom2::video::kChatMauveLoResPalette[13] };
    const uint32_t* pal = paletteB ? palB : palA;

    uint8_t dots[kWidth80];
    for (int y = firstScanline; y < lastScanline; ++y) {
        const uint16_t rowAddr = hgrRowAddress(y, videoHgrPage2(state));
        uint32_t* outRow = frame80.data() + static_cast<size_t>(y) * kWidth80;
        for (int c = 0; c < 40; ++c) {
            const uint8_t auxB  = aux_ [rowAddr + c];
            const uint8_t mainB = main_[rowAddr + c];
            for (int i = 0; i < 7; ++i) {
                dots[c * 14 + i]     = static_cast<uint8_t>((auxB  >> i) & 1u);
                dots[c * 14 + 7 + i] = static_cast<uint8_t>((mainB >> i) & 1u);
            }
        }
        for (int d = 0; d < kWidth80; d += 2) {
            const unsigned code = dots[d] | (dots[d + 1] << 1);
            outRow[d] = outRow[d + 1] = pal[code];
        }
    }
}

// Eve TXTGREEN and the RVB Graph's text colour are a post-pass over
// whatever painted the text rows: the decision tree has a dozen exits and
// the text painters are shared with every other pipeline, so the tint is
// applied once per band (renderInternalBand) — and once over the composite
// mixed-text patch, which paints rows 160-191 outside that tree.
void Apple2Display::textTintPass(const Memory& mem, const Memory::DisplayState& state,
                                 int scanY0, int scanY1, int x0, int x1)
{
    if (chatMauveActive()) {
        const auto tm = chatMauve->textMode(state.eightyCol, /*an3On=*/!state.dhgr);
        if (tm == LeChatMauveCard::TextMode::Green)
            // Green text is one of the card's sixteen colours: [B] Eve manual
            // § IV-6, "Nous disposons au total de 16 couleurs différentes",
            // and p. 121, the 4-bit code on XRGB1/2/4/8 (page images; IV-6 is p. 46);
            // [E] that the Péritel's analogue output comes from that code
            // alone. Code 12, the manual's "vert" (pp. 28, 46; 4 is
            // "vert foncé"): [B] Eve PLA T46 (text, TXTGREEN) drives F1 + F5
            // = XRGB8 + XRGB4 (roles inferred, docs/chatmauve_plan.md § 3.5.1).
            tintText(state, scanY0, scanY1, chatMauvePalette()[12], 0, x0, x1);
        else if (tm == LeChatMauveCard::TextMode::Tinted)
            tintText(state, scanY0, scanY1,
                     chatMauvePalette()[chatMauve->textTintColour() & 0x0F], 0, x0, x1,
                     chatMauve->tintKeepsInverseWhite() ? &mem : nullptr);
    }
    // A VidHD's IIgs text colours ($C022) on the Apple's own text, when the
    // card is not showing its Super Hi-Res picture and the monitor is not a
    // monochrome one (its lit dot is not white, so there is nothing to map;
    // a frame the CARD draws in white on black — CardModeScope — is tinted).
    // Line by line: the card follows $C022 along the beam (VidHDCard.h), so
    // each run of lines with one pair is remapped on its own.
    if (!cardVideo_ || cardOwnsMonitor(state.textMode, state.an0) ||
        (isMonochrome() && !monoForcedByCard_))
        return;
    const uint64_t at = cardFrameStart(mem);
    int y = std::max(scanY0, 0);
    const int yEnd = std::min(scanY1, static_cast<int>(kHeight));
    while (y < yEnd) {
        uint32_t fg = 0, bg = 0;
        const bool on = cardTextColoursAt(at, y, fg, bg);
        int run = y + 1;
        for (uint32_t f2 = 0, b2 = 0; run < yEnd; ++run) {
            const bool on2 = cardTextColoursAt(at, run, f2, b2);
            if (on2 != on || (on && (f2 != fg || b2 != bg))) break;
        }
        if (on) tintText(state, y, run, fg, bg, x0, x1);
        y = run;
    }
}

// Text in one colour: Eve TXTGREEN ([B] Eve manual p. 119: «remplace la visualisation monochrome
// blanche des écrans texte 40 et 80 colonnes par une visualisation monochrome verte»; the shade is palette code 12, [B] — see textTintPass)
// and the RVB Graph's CT. The text
// painters put pure white on pure black, so remapping white in the text
// rows of the band is the whole effect.
void Apple2Display::tintText(const Memory::DisplayState& state, int scanY0, int scanY1,
                             uint32_t colour, uint32_t background, int x0, int x1,
                             const Memory* keepInverseOf)
{
    int lo = 0, hi = 0;
    if (state.textMode) {
        if (!bandScanlines(scanY0, scanY1, 0, kHeight, &lo, &hi)) return;
    } else if (state.mixedMode) {
        if (!bandScanlines(scanY0, scanY1, 160, kHeight, &lo, &hi)) return;
    } else {
        return;
    }
    const int w = useFrame80_ ? kWidth80 : kWidth;
    uint32_t* base = useFrame80_ ? frame80.data() : frame.data();
    const int xa = std::max(0, x0);
    const int xb = (x1 < 0) ? w : std::min(w, x1);
    // The Video-7: inverse and flashing characters (below $80) keep their
    // black and white ([B] Video-7 64K RGB Interface Manual p. 3 and § 7.1
    // p. 35 for inverse; [D] AppleWin UpdateText40/80ColorCell @
    // 7fd7fd7c, for flashing too). The cell's byte decides: main in
    // 40 columns, aux then main in 80.
    const uint8_t* mainRam = keepInverseOf ? keepInverseOf->data() : nullptr;
    const int cells = state.eightyCol ? 80 : 40;
    const int cellW = w / cells;
    for (int y = lo; y < hi; ++y) {
        uint32_t* row = base + static_cast<size_t>(y) * w;
        const uint16_t rowAddr = mainRam ? textRowAddress(y / 8, videoTextPage2(state)) : 0;
        for (int x = xa; x < xb; ++x) {
            if (mainRam) {
                const int cell = x / cellW;
                uint8_t ch = 0xFF;
                if (state.eightyCol) {
                    const int col = cell / 2;
                    ch = (cell & 1) ? mainRam[rowAddr + col] : (auxRam ? auxRam[rowAddr + col] : 0xFF);
                } else {
                    ch = mainRam[rowAddr + cell];
                }
                if (ch < 0x80) continue;
            }
            if (row[x] == 0xFFFFFFFFu) row[x] = colour;
            // background == 0: leave the paper alone (no alpha-0 colour is
            // ever painted, so 0 is free as "not asked").
            else if (background && row[x] == 0xFF000000u) row[x] = background;
        }
    }
}

// GR + MIXED with the card's colour text (Video-7 F/B, Eve TXT16 — 80COL
// off): the lo-res rows as usual, bridged to 560, and rows 20-23 through
// the fg/bg painter. [B] Video-7 64K RGB Interface Manual § 7.3 p. 35 and
// App. A row 9 (page images): lo-res mixes with F/B text; § 7.5 p. 36, F/B
// hi-res the same. [D] MAME `text_update` @ e1479b7a, the same.
bool Apple2Display::renderChatMauveGrMixed(Memory& mem, const Memory::DisplayState& state,
                                           int scanY0, int scanY1)
{
    if (state.textMode || state.hiRes || !state.mixedMode || state.eightyCol ||
        !mem.isIIE() || auxRam == nullptr ||
        chatMauve->textMode(state.eightyCol, /*an3On=*/!state.dhgr)
            != LeChatMauveCard::TextMode::Color)
        return false;
    int gLo = 0, gHi = 0;
    if (bandScanlines(scanY0, scanY1, 0, kMixedTextFirstScanline, &gLo, &gHi)) {
        renderLoRes(mem, state, gLo / 4, (gHi + 3) / 4, 0, 40, gLo, gHi);
        upscaleFrameToFrame80(gLo, gHi);
    }
    renderChatMauveMixedColourText(mem, state, scanY0, scanY1);
    setUseFrame80(true);
    return true;
}

bool Apple2Display::renderChatMauveMixedColourText(Memory& mem,
                                                   const Memory::DisplayState& state,
                                                   int scanY0, int scanY1)
{
    if (!chatMauve || !mem.isIIE() || auxRam == nullptr ||
        chatMauve->textMode(state.eightyCol, /*an3On=*/!state.dhgr)
            != LeChatMauveCard::TextMode::Color)
        return false;
    int tLo = 0, tHi = 0;
    if (bandRows(scanY0, scanY1, 20, 24, &tLo, &tHi))
        renderTextChatMauveFgBg(mem, state, tLo, tHi, scanY0, scanY1,
                                chatMauve->auxHiNibbleIsForeground());
    return true;
}
