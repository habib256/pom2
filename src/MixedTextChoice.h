// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later
//
// MixedTextChoice — what the four text lines of a MIXED screen look like in a
// composite colour display mode: one setting for every such mode (CRT
// Settings ▸ "MIXED text", key `ntsc_mixed_text`). No renderer, no ImGui:
// the choice, its settings spelling, and the one rule that turns it into
// "is the band coloured" — read by Apple2Display_Burst.cpp (mixedTextDots_),
// CrtPanelPolicy.h and the tests.
//
// The machine: an NTSC-decoded Apple II sends that text WITH its colour
// burst, so a colour monitor fringes it green and violet.
//   [B] Sather, Understanding the Apple IIe p. 8-6: "The COLOR BURST is not
//       inhibited during TEXT time in MIXED mode, so the four lines of text
//       at the bottom of the screen in MIXED displays have coloration
//       (green, violet, and white ...)"; p. 8-16; Understanding the Apple II
//       p. 8-5 and Appendix G p. G-2.
// A PAL //e cuts that text's chroma at its colour latch (Sather Fig. 8.6),
// so the choice never reaches it; nor monochrome, nor RGB, nor a band a
// VidHD draws crisp: whose text it colours (its $C022 tint is painted on the
// crisp band — a fringed band has no exact white to remap), or, untinted,
// in every Video Mode but NTSC/PAL (`vidhd::mixedBandCrisp`,
// VidHDPreferences.h, where the reasoning and its sources are).
//   [F] That exception is an assumption. For it: the VidHD is "all-digital
//       ... upscaled directly from the byte values" ([B] VidHD Manual 1.2
//       p. 1), so it draws glyphs from bytes, not from a composite signal,
//       and the IIgs it copies draws TBCOLOR text crisp, MIXED band included
//       ([D] MAME apple2video.cpp:788-793, :1208-1210 @ mame0289); its
//       NTSC/PAL mode "models the appearance ... on a composite video
//       monitor" ([B] manual p. 4), so an untinted band follows this choice
//       there. Settled by: a photograph of a VidHD's HDMI picture of a MIXED
//       screen in each Video Mode, with and without $C022 set (VidHDCard.h).
//   [D] MAME apple2video.cpp @ caca3844d9a9 :767-768, :1250-1253 — MAME
//       colours that text only with its "Text color" machine setting
//       ("Off" / "40-column only" / "On"), Off by default: its colour tables
//       draw the band crisp unless asked.

#ifndef POM2_MIXED_TEXT_CHOICE_H
#define POM2_MIXED_TEXT_CHOICE_H

#include <cstdint>
#include <cstring>

namespace pom2 {

enum class MixedText : std::uint8_t {
    /// What each display mode does on its own: the modes that decode the
    /// video signal (OpenEmulator x2, AppleWin) colour the band, as the
    /// machine does; the colour-table modes (NTSC (MAME) x3, the RGB mode
    /// with no card) draw it crisp, as MAME does by default.
    PipelineDefault,
    /// Every composite colour mode colours the band: the real NTSC
    /// machine's picture, in the colour-table modes too.
    Coloured,
    /// Every mode draws it crisp and colourless, as a PAL //e does — not
    /// what an NTSC machine does, a readability choice.
    Crisp,
};

/// Is the MIXED band's text coloured, in a composite colour mode, on a
/// machine decoded by the NTSC rules, with no card colouring its text?
/// `signalPipeline`: the mode demodulates the video signal (OpenEmulator,
/// AppleWin); false for the colour tables. The caller keeps PAL //e,
/// monochrome, RGB and card-tinted text out.
constexpr bool mixedTextColoured(MixedText c, bool signalPipeline)
{
    return c == MixedText::Coloured || (c == MixedText::PipelineDefault && signalPipeline);
}

/// The settings spelling: `default` | `coloured` | `crisp`.
constexpr const char* mixedTextKey(MixedText c)
{
    return c == MixedText::Coloured ? "coloured" : c == MixedText::Crisp ? "crisp" : "default";
}

/// The choice a settings value names; `fallback` for anything else (an
/// empty string included).
inline MixedText mixedTextFromKey(const char* s, MixedText fallback = MixedText::PipelineDefault)
{
    if (!s) return fallback;
    if (std::strcmp(s, "default") == 0)  return MixedText::PipelineDefault;
    if (std::strcmp(s, "coloured") == 0) return MixedText::Coloured;
    if (std::strcmp(s, "crisp") == 0)    return MixedText::Crisp;
    return fallback;
}

}  // namespace pom2

#endif  // POM2_MIXED_TEXT_CHOICE_H
