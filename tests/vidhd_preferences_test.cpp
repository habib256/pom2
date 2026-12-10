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

// vidhd_preferences — the VidHD Control Panel's rules (VidHDPreferences.h),
// GLFW- and ImGui-free: the defaults are the manual's "Standards", the
// settings spelling round-trips and refuses nothing it does not know, the
// scan-line gaps, the MIXED band rule, the grey rule, the Text choices.

#include "VidHDPreferences.h"

#include <cstdio>
#include <map>
#include <string>

namespace {

int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

// The two calls the templates make, on a map.
struct FakeSettings {
    std::map<std::string, std::string> s;
    std::map<std::string, bool> b;
    std::string getString(const std::string& k, const std::string& def) const
    { auto it = s.find(k); return it == s.end() ? def : it->second; }
    bool getBool(const std::string& k, bool def) const
    { auto it = b.find(k); return it == b.end() ? def : it->second; }
    void setString(const std::string& k, std::string v) { s[k] = std::move(v); }
    void setBool(const std::string& k, bool v) { b[k] = v; }
};

}  // namespace

int main()
{
    namespace vh = pom2::vidhd;

    // [B] Manual 1.2 p. 3: Monochrome No, Video Mode HDTV, Show Scan-lines
    // Light, Wide Borders Yes.
    const vh::Preferences d;
    expect(d.monochrome == vh::Monochrome::No && d.videoMode == vh::VideoMode::Hdtv &&
           d.scanLines == vh::ScanLines::Light && d.wideBorders, "the defaults are the card's Standards");

    FakeSettings fresh;
    expect(vh::loadPreferences(fresh) == d, "an empty settings file gives the defaults");

    vh::Preferences p;
    p.videoMode = vh::VideoMode::Iigs;
    p.monochrome = vh::Monochrome::HiResAndDhgr;
    p.scanLines = vh::ScanLines::Dark;
    p.wideBorders = false;
    FakeSettings st;
    vh::storePreferences(st, p);
    expect(st.s["vidhd_video_mode"] == "iigs" && st.s["vidhd_monochrome"] == "hires_dhgr" &&
           st.s["vidhd_scanlines"] == "dark" && !st.b["vidhd_wide_borders"], "the settings spelling");
    expect(vh::loadPreferences(st) == p, "store then load round-trips");
    st.s["vidhd_video_mode"] = "plasma";
    expect(vh::loadPreferences(st).videoMode == vh::VideoMode::Hdtv, "an unknown value is the default");
    for (int i = 0; i < 4; ++i)
        expect(vh::videoModeFromKey(vh::kVideoModeKeys[i]) == static_cast<vh::VideoMode>(i) &&
               vh::scanLinesFromKey(vh::kScanLineKeys[i]) == static_cast<vh::ScanLines>(i),
               "every key names its own choice");

    // [C] firmware 1.15: names No, Light, Medium, Dark index the shift /
    // mask tables, gap = p − ((p >> s) & m) — 100 / 75 / 50 / 0 %
    // (VidHDPreferences.h). The stored key still names the same choice.
    expect(vh::scanLineGapPercent(vh::ScanLines::Light) == 75 &&
           vh::scanLineGapPercent(vh::ScanLines::Medium) == 50 &&
           vh::scanLineGapPercent(vh::ScanLines::Dark) == 0 &&
           vh::scanLineGapPercent(vh::ScanLines::No) == 100, "the gap brightness per choice");
    expect(vh::scanLineGap(vh::ScanLines::Light, 0xFFFF8040u) == 0xFFC06030u &&
           vh::scanLineGap(vh::ScanLines::Medium, 0xFFFF8040u) == 0xFF804020u &&
           vh::scanLineGap(vh::ScanLines::Dark, 0xFFFF8040u) == 0xFF000000u &&
           vh::scanLineGap(vh::ScanLines::No, 0xFFFF8040u) == 0xFFFF8040u,
           "the gap row: c − c/4, c − c/2, black, whole");
    expect(vh::scanLinesFromKey("light") == vh::ScanLines::Light &&
           vh::scanLinesFromKey("dark") == vh::ScanLines::Dark,
           "a saved scan-lines key keeps its choice");

    expect(vh::mixedBandCrisp(vh::VideoMode::Hdtv, false) &&
           vh::mixedBandCrisp(vh::VideoMode::HdtvBw, false) &&
           vh::mixedBandCrisp(vh::VideoMode::Iigs, false), "HDTV, HDTV B&W, IIGS: a crisp MIXED band");
    expect(!vh::mixedBandCrisp(vh::VideoMode::NtscPal, false),
           "NTSC/PAL: the band follows the user's MIXED text choice");
    expect(vh::mixedBandCrisp(vh::VideoMode::NtscPal, true), "a tinted band is crisp in every mode");

    // [C] firmware 1.15: grey is the Video Mode's alone; $C021 bit 7 is the
    // panel's "Hi-Res and DHGR" monochrome flag.
    expect(vh::drawsGrey(vh::VideoMode::HdtvBw) && !vh::drawsGrey(vh::VideoMode::Hdtv) &&
           !vh::drawsGrey(vh::VideoMode::Iigs) && !vh::drawsGrey(vh::VideoMode::NtscPal),
           "grey: HDTV Black & White only");
    expect(vh::monochromeFlag(0x80) && vh::monochromeFlag(0xFF) && !vh::monochromeFlag(0x7F),
           "$C021 bit 7: the Hi-Res and DHGR monochrome flag");

    // The Text choices: the manual's seventeen, White first, no Black.
    bool noBlack = true;
    for (uint8_t c : vh::kTextChoices) noBlack = noBlack && c != 0 && c < 18;
    expect(vh::kTextChoices[0] == 15 && vh::kTextChoices[1] == 16 && vh::kTextChoices[2] == 17 && noBlack,
           "Text: White, Green P31, Amber P3, then the IIgs colours but Black");
    expect(std::string(vh::kColourLabels[16]) == "Green P31 Monitor II" &&
           std::string(vh::kColourLabels[17]) == "Amber P3", "the phosphors' names");

    if (failures) { std::printf("vidhd_preferences: %d failure(s)\n", failures); return 1; }
    std::printf("vidhd_preferences: OK\n");
    return 0;
}
