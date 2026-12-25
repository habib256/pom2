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
/// Hi-Res or Double Hi-Res graphics" ([B] manual 1.2 p. 3).
enum class Monochrome : std::uint8_t { No, HiResAndDhgr, Dhgr };
/// "Show Scan-lines": "How to display the separation of individual Apple II
/// scan lines" ([B] manual 1.2 p. 4).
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

/// Labels, in enum order: [B] manual 1.2 pp. 3-4 (its "Double High-Res (DHGR)" shortened).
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
/// [C] VidHD firmware 1.15 (`usr/bin/vidhd`, sha256 94c25a87…c26dbd; "va" =
///     virtual address, a .text/.rodata file offset is va − 0x400000, a
///     .data one va − 0x410000). The panel's names (pointer table va
///     0x4129f8) are ordered No, Light, Medium, Dark, and `Video_Report`
///     (va 0x4099a0-0x4099dc) takes the chosen index into
///     `au8VisibleScanLineShift` (va 0x4264a8, file 0x164a8: 0, 2, 1, 0) and
///     `au64VisibleScanLineMask` (va 0x4264b0, file 0x164b0: 0, $1CE7…,
///     $3DEF…, $FFFF…). `DrawVideo` paints four rows of each line whole and
///     the fifth as gap = p − ((p >> shift) & mask) on packed ARGB1555
///     pixels (va 0x40ac40-0x40ac58, the four rows stored at 0x40ac60, the
///     gap at 0x40ac8c): No p (100 %), Light p − p/4 (75 %), Medium p − p/2
///     (50 %), Dark 0. Until 2026-12-10 POM2 read the table as a brightness
///     and had Light 50 %, Medium 25 % (an [F] on the order).
/// The firmware's index order (No first) is its left/right cycle; POM2 lists
/// the choices in the manual's printed order (p. 4) and stores only the key,
/// so a saved `vidhd_scanlines` keeps naming the same choice.
constexpr int scanLineGapPercent(ScanLines s)
{
    return s == ScanLines::Light ? 75 : s == ScanLines::Medium ? 50 : s == ScanLines::Dark ? 0 : 100;
}

/// The gap row's colour for a lit pixel `abgr` (0xAABBGGRR), as the
/// firmware computes it: each component c becomes c − (c >> shift) — c − c/4
/// for Light, c − c/2 for Medium. [F] The card subtracts on 5-bit
/// components, POM2 on its 8-bit ones: the floor rounds at a different
/// place (at most one 5-bit step). Settled by: nothing short of an HDMI
/// capture; the rule itself is [C] (scanLineGapPercent).
constexpr std::uint32_t scanLineGap(ScanLines s, std::uint32_t abgr)
{
    if (s == ScanLines::No) return abgr;
    if (s == ScanLines::Dark) return abgr & 0xFF000000u;
    const int shift = s == ScanLines::Light ? 2 : 1;
    const std::uint32_t mask = shift == 1 ? 0x007F7F7Fu : 0x003F3F3Fu;
    return abgr - (((abgr & 0x00FFFFFFu) >> shift) & mask);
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

/// Does the card draw its picture in grey? Only HDTV Black & White
/// ("Grayscale like a crisp black and white CRT TV", [B] manual p. 4):
/// [C] firmware 1.15 picks `ColorIndex_ColorTable_GS_GRAY` when the Video
/// Mode index is 3 (HDTV B&W) — the $C022 case va 0x412248 → 0x412634, the
/// $C034 case va 0x4120e0 → 0x412618 — and nothing else.
/// NOT $C021 bit 7 (POM2 greyed on it until 2026-12-10, after [D]
/// SuperDuperDisplay MemoryManager.cpp:222-228 @ b49a4916 and the IIgs's
/// colour-off bit, [B] Apple IIgs Hardware Reference p. 82): on the card it
/// is the Control Panel's "Monochrome: Hi-Res and DHGR" flag
/// (monochromeFlag below).
constexpr bool drawsGrey(VideoMode m)
{
    return m == VideoMode::HdtvBw;
}

/// $C021 MONOCOLOR bit 7, as the card reads it: the same flag the panel's
/// "Monochrome: Hi-Res and DHGR" sets — HGR and DHGR in monochrome, Super
/// Hi-Res untouched.
/// [C] firmware 1.15: the $C021 case (va 0x412268, writes only: it skips a
///     packet with type bit 3, the bit the $C01F case at va 0x41228c
///     requires — a read) stores bit 7 at state+0x20164; the panel's
///     Monochrome choice (names va 0x412a18: No, Hi-Res and DHGR, Double
///     Hi-Res (DHGR)) stores 1 there AND in the NEWVIDEO-bit-5 field
///     state+0x20178 for "Hi-Res and DHGR" (va 0x409a14), only the second for
///     "DHGR" (va 0x409d30), clears both for No (va 0x409c30). The mode
///     select (va 0x409240-0x40931c) makes HGR mode 5 + flag and colour DHGR
///     mode 7 + flag (NEWVIDEO bit 5 forces 8); SHR (mode 9) never reads it.
///     In the IIGS Video Mode the lo-res painter leaves the colour table when
///     it is set (va 0x40c800 → 0x40d598, the HDTV modes' path).
/// [F] Whether modes 6 and 8 paint white or the text colour; POM2 paints
///     white on black. Settled by: an HDMI capture of HGR after POKE
///     49185,128 with a coloured $C022.
/// POM2 ORs the register with the panel's choice (a host preference kept
/// across launches, by the owner's decision of 2026-12-05); on the card the
/// two share one field, so a program writing $C021 = 0 would also undo the
/// panel's "Hi-Res and DHGR".
constexpr bool monochromeFlag(std::uint8_t monoColor) { return (monoColor & 0x80) != 0; }

/// The Control Panel's Text colours: the sixteen IIgs colour numbers, then
/// Green P31 (16) and Amber P3 (17) — the firmware's table order
/// (VidHDCard::colourTable). Labels as the manual names them ([B] 1.2 p. 4); the
/// IIgs numbers ("Deep Red" is 1, …) are the table's.
inline constexpr const char* kColourLabels[18] = {
    "Black", "Deep Red", "Dark Blue", "Purple", "Dark Green", "Dark Gray",
    "Medium Blue", "Light Blue", "Brown", "Orange", "Light Gray", "Pink",
    "Light Green", "Yellow", "Aquamarine", "White", "Green P31 Monitor II", "Amber P3",
};

/// The Text choices in the manual's order ([B] 1.2 p. 4: "White, Green P31 Monitor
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
