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

// VidHDPreferences — the VidHD's Control Panel, as POM2 offers it: the
// choices, their order, their settings spelling, and what each one does to
// the picture. GLFW- and ImGui-free, so the rules are pinned by a unit test
// (`vidhd_preferences`) rather than living inside a panel callback; the
// panel is MainWindow_VidHD.cpp, the card VidHDCard.h.
//
// [B] VidHD Manual 1.2 (Blue Shift, 2023) pp. 3-4, "Control Panel": the
//     settings and their defaults ("Defaults are indicated by ..."):
//     Monochrome No · Video Mode HDTV · Text Columns 40 · Show Scan-lines
//     Light · Text White · Background Black · Border Black · Wide Borders
//     Yes · Language U.S.A. · Rate 60 Hz. "VidHD keeps its Control Panel
//     settings only for the current session as the current firmware does
//     not save settings to non-volatile memory."
//
// Two kinds of setting, by the owner's decision (2026-12-05):
//   * PREFERENCES — Video Mode, Monochrome, Show Scan-lines, Wide Borders —
//     are POM2's (`vidhd_*` keys), kept across launches like a display
//     mode: they change how the card's picture is drawn and nothing a
//     program can read. Not in a session.
//   * The SCREEN COLOURS — Text, Background, Border — are the card's
//     REGISTERS ($C022 / $C034, the same image a program writes: [C] the
//     firmware 1.15 Control Panel, VidHDCard.h). Guest-visible state, so
//     never persisted by POM2: back to white on black at power-on, as on the
//     card, and carried by a session (`VDHD` v3).
// Text Columns, Language and Rate are not offered (DEV.md § VidHD, the
// backlog): the extended text modes are the card's firmware; the language
// and the rate are $C02B, latched but not acted on.

#ifndef POM2_VIDHD_PREFERENCES_H
#define POM2_VIDHD_PREFERENCES_H

#include <cstdint>
#include <cstring>

namespace pom2::vidhd {

/// "Video Mode", in the manual's order (p. 4). The firmware's own table is
/// ordered NTSC/PAL, IIGS, HDTV, HDTV B&W ([C] firmware 1.15); the order
/// here is the panel's, and only the settings spelling is stored.
enum class VideoMode : std::uint8_t { Hdtv, HdtvBw, NtscPal, Iigs };
/// "Monochrome": "Choose whether to force monochrome mode when displaying
/// Hi-Res or Double Hi-Res graphics" (manual p. 4).
enum class Monochrome : std::uint8_t { No, HiResAndDhgr, Dhgr };
/// "Show Scan-lines": "How to display the separation of individual Apple II
/// scan lines" (manual p. 4).
enum class ScanLines : std::uint8_t { Light, Medium, Dark, No };

struct Preferences {
    VideoMode  videoMode   = VideoMode::Hdtv;      // the card's "Standards"
    Monochrome monochrome  = Monochrome::No;
    ScanLines  scanLines   = ScanLines::Light;
    bool       wideBorders = true;
    bool operator==(const Preferences& o) const
    {
        return videoMode == o.videoMode && monochrome == o.monochrome &&
               scanLines == o.scanLines && wideBorders == o.wideBorders;
    }
    bool operator!=(const Preferences& o) const { return !(*this == o); }
};

/// Labels, in enum order, as the manual prints them.
inline constexpr const char* kVideoModeLabels[4] = { "HDTV", "HDTV Black & White", "NTSC/PAL", "IIGS" };
inline constexpr const char* kMonochromeLabels[3] = { "No", "Hi-Res and DHGR", "DHGR" };
inline constexpr const char* kScanLineLabels[4]  = { "Light", "Medium", "Dark", "No" };
/// Settings spellings, in enum order.
inline constexpr const char* kVideoModeKeys[4]  = { "hdtv", "hdtv_bw", "ntsc_pal", "iigs" };
inline constexpr const char* kMonochromeKeys[3] = { "no", "hires_dhgr", "dhgr" };
inline constexpr const char* kScanLineKeys[4]   = { "light", "medium", "dark", "no" };

/// The index `s` names in `keys` (n entries), or `fallback` for anything else.
inline int keyIndex(const char* s, const char* const* keys, int n, int fallback)
{
    if (!s) return fallback;
    for (int i = 0; i < n; ++i)
        if (std::strcmp(s, keys[i]) == 0) return i;
    return fallback;
}
inline VideoMode videoModeFromKey(const char* s)
{ return static_cast<VideoMode>(keyIndex(s, kVideoModeKeys, 4, 0)); }
inline Monochrome monochromeFromKey(const char* s)
{ return static_cast<Monochrome>(keyIndex(s, kMonochromeKeys, 3, 0)); }
inline ScanLines scanLinesFromKey(const char* s)
{ return static_cast<ScanLines>(keyIndex(s, kScanLineKeys, 4, 0)); }

/// The brightness of a scan line's GAP line, in percent.
/// [C] VidHD firmware 1.15 (`usr/bin/vidhd`), `au8VisibleScanLineShift`
///     (file offset 0x164a8: 0, 2, 1, 0) and `au64VisibleScanLineMask`
///     (0x164b0: 0, $1CE7…, $3DEF…, $FFFF…): each ARGB1555 component of the
///     gap line shifted right and masked — 0 %, 25 %, 50 % and 100 %.
/// [F] Which panel choice takes which entry. The table read in panel order
///     would give Light 0 %, Medium 25 %, Dark 50 %, No 100 % — "Light"
///     scan-lines as black gaps, against their names. POM2 takes the order
///     the names say: Light 50 %, Medium 25 %, Dark 0 %, No 100 %. Settled
///     by: a photograph of a VidHD's picture at "Light" and at "Dark", or
///     the index path through `Video_Simulate` traced.
constexpr int scanLineGapPercent(ScanLines s)
{
    return s == ScanLines::Light ? 50 : s == ScanLines::Medium ? 25 : s == ScanLines::Dark ? 0 : 100;
}

/// Is the MIXED band's text drawn crisp under the card?
/// [F] An inference, not a measurement. In HDTV, HDTV Black & White and
/// IIGS the card draws the band from bytes, crisp: the manual's HDTV is
/// "most of the NTSC artifacts removed", its IIGS models "an RGB video
/// monitor" ([B] manual p. 4), and an RGB IIgs draws MIXED text crisp
/// ([D] MAME apple2video.cpp:788-793 @ mame0289). In NTSC/PAL the card
/// "models the appearance ... on a composite video monitor" ([B] manual
/// p. 4) and "models NTSC color fringe artifacts" ([B] J. Brooks,
/// comp.sys.apple2, 2018-07-24) — and a composite IIgs's MIXED text is
/// fringed ([B] Apple IIgs Hardware Reference p. 82) — so the band follows
/// the user's MIXED text choice there, like an Apple's own. Except under a
/// text TINT ($C022 off white on black, or a panel colour): a fringed band
/// has no exact white to remap (`tintText`), so a tinted band is crisp in
/// every mode. Settled by: photographs of a VidHD's MIXED screen in each
/// Video Mode, with and without $C022 set.
constexpr bool mixedBandCrisp(VideoMode m, bool tinted)
{
    return tinted || m != VideoMode::NtscPal;
}

/// Does the card draw its picture in grey? HDTV Black & White ("Grayscale
/// like a crisp black and white CRT TV", [B] manual p. 4), or a program's
/// MONOCOLOR bit 7 ($C021: "Monochrome display mode", [B] manual p. 6 — the
/// IIgs's colour-off bit: "whether the composite video signal consists of
/// color or gradations of gray. If bit 7 is 1, video displays in
/// black-and-white", [B] Apple IIgs Hardware Reference p. 82, read as OCR;
/// [D] SuperDuperDisplay
/// MemoryManager.cpp:222-228 @ b49a4916 sets its greyscale switch
/// (`A2SS_GREYSCALE`) from it; [F] what the card does with it).
constexpr bool drawsGrey(VideoMode m, std::uint8_t monoColor)
{
    return m == VideoMode::HdtvBw || (monoColor & 0x80) != 0;
}

/// The Control Panel's Text colours: the sixteen IIgs colour numbers, then
/// Green P31 (16) and Amber P3 (17) — the firmware's table order
/// (VidHDCard::colourTable). Labels as the manual names them (p. 4); the
/// IIgs numbers ("Deep Red" is 1, …) are the table's.
inline constexpr const char* kColourLabels[18] = {
    "Black", "Deep Red", "Dark Blue", "Purple", "Dark Green", "Dark Gray",
    "Medium Blue", "Light Blue", "Brown", "Orange", "Light Gray", "Pink",
    "Light Green", "Yellow", "Aquamarine", "White", "Green P31 Monitor II", "Amber P3",
};

/// The Text choices in the manual's order (p. 4: "White, Green P31 Monitor
/// II, Amber P3, Deep Red, ..."), as colour numbers. Black is not one of
/// them; a program may still set it through $C022.
inline constexpr std::uint8_t kTextChoices[17] = {
    15, 16, 17, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14,
};

/// What a Video Mode does in POM2, in one line for the panel. Honest about
/// the two that are not modelled: the card's own artifact rules live in
/// firmware tables (`ColorModel_aacolor*`, 64 KB each) nobody has reversed.
constexpr const char* videoModeEffect(VideoMode m)
{
    return m == VideoMode::HdtvBw  ? "The card's picture in grey: text and border through the card's grey table, graphics in white on black."
         : m == VideoMode::Iigs    ? "Lo-res and double lo-res in the card's IIgs colours (a colour-table rendition)."
         : m == VideoMode::NtscPal ? "Drawn in POM2's display mode (the card's own NTSC rules are not known); the MIXED text follows your choice."
                                   : "Drawn in POM2's display mode (the card's own HDTV rules are not known); the MIXED text stays crisp.";
}

/// The preferences as the settings hold them (`vidhd_video_mode`,
/// `vidhd_monochrome`, `vidhd_scanlines`, `vidhd_wide_borders`); an absent
/// or unknown value is the card's default. A template so this header needs
/// no Settings (any type with getString / getBool works: the unit test's).
template <class S>
Preferences loadPreferences(const S& settings)
{
    Preferences p;
    p.videoMode   = videoModeFromKey(settings.getString("vidhd_video_mode", "hdtv").c_str());
    p.monochrome  = monochromeFromKey(settings.getString("vidhd_monochrome", "no").c_str());
    p.scanLines   = scanLinesFromKey(settings.getString("vidhd_scanlines", "light").c_str());
    p.wideBorders = settings.getBool("vidhd_wide_borders", true);
    return p;
}
template <class S>
void storePreferences(S& settings, const Preferences& p)
{
    settings.setString("vidhd_video_mode", kVideoModeKeys[static_cast<int>(p.videoMode)]);
    settings.setString("vidhd_monochrome", kMonochromeKeys[static_cast<int>(p.monochrome)]);
    settings.setString("vidhd_scanlines", kScanLineKeys[static_cast<int>(p.scanLines)]);
    settings.setBool("vidhd_wide_borders", p.wideBorders);
}

}  // namespace pom2::vidhd

#endif  // POM2_VIDHD_PREFERENCES_H
