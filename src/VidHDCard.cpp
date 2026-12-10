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

#include "VidHDCard.h"

#include <algorithm>

namespace {
// Snapshot blob: magic, version, the latched registers, the panel's phosphor.
// v1 (v0.9.7) and v2 held $C022 $C029 $C034 $C035; v3 (2026-12-05) adds
// $C021 $C02B $C068 $C06E and the Control Panel's text phosphor, after them
// so the first nine bytes keep their meaning. AppleWin's unit
// (VidHD.cpp:170-180 @ d3c98bae) saves the four plus its ][+ memory mode,
// which POM2 does not model.
constexpr uint8_t kMagic[4] = { 'V', 'D', 'H', 'D' };
constexpr uint8_t kVersion  = 3;
constexpr std::size_t kV2Bytes = 4 + 1 + 4;
constexpr std::size_t kV3Bytes = kV2Bytes + 5;

// [C] VidHD firmware 1.15 (`usr/bin/vidhd`, 2019-02-15), the colour tables
// as ARGB1555 words (bit 15 alpha, then 5 bits each of R, G, B), read from
// the file: `ColorIndex_ColorTable_GS` at file offset 0x164f8 (.data, va
// 0x4264f8) and `ColorIndex_ColorTable_GS_GRAY` at 0x164d0 (va 0x4264d0), 18
// entries each — the sixteen
// IIgs colour numbers, then Green P31 (16) and Amber P3 (17). The GS table
// is the IIgs's (TN IIgs #63's master colours, rounded to 5 bits); the grey
// one tracks their BT.601 luminance.
constexpr uint16_t kColourGs[18] = {
    0x8000, 0xEC06, 0x8013, 0xEC9B, 0x81C4, 0xA94A, 0x909F, 0xB2BF, 0xC540,
    0xFD80, 0xD6B5, 0xFE71, 0x8B60, 0xFFE0, 0xA3F3, 0xFFFF, 0x97E0, 0xFEA0,
};
constexpr uint16_t kColourGsGray[18] = {
    0x8000, 0xA529, 0x8842, 0xB5AD, 0xA529, 0xA94A, 0x9CE7, 0xCE73, 0xAD6B,
    0xC210, 0xD6B5, 0xDAD6, 0xC210, 0xEF7B, 0xDEF7, 0xFFFF, 0xD294, 0xDAD6,
};

// ARGB1555 → 0xAABBGGRR, each 5-bit component widened by bit replication
// ([F] the firmware never widens — its framebuffer is ARGB1555 — so the
// widening is the Allwinner display engine's, not known; header).
constexpr uint32_t argb1555(uint16_t w)
{
    const uint32_t r = (w >> 10) & 0x1Fu, g = (w >> 5) & 0x1Fu, b = w & 0x1Fu;
    const auto x = [](uint32_t c) { return (c << 3) | (c >> 2); };
    return 0xFF000000u | (x(b) << 16) | (x(g) << 8) | x(r);
}

// The beam record keeps three PAL frames of stores (65 × 312 cycles each),
// enough for the frame the display paints (the last one published), and at
// most this many stores per register — past it the oldest fold into the base.
constexpr uint64_t kBeamKeepCycles = 3ull * 65ull * 312ull;
constexpr std::size_t kBeamCap = 16384;
// The line's first visible byte, in beam cycles from the line's start
// (Apple2Display_Beam.cpp: the visible bytes are hpos 25-64).
constexpr uint64_t kFirstVisibleCycle = 25;

uint64_t lineCycle(uint64_t frameStart, int line)
{
    const uint64_t off = static_cast<uint64_t>(std::max(line, 0)) * 65u + kFirstVisibleCycle;
    return frameStart > ~uint64_t{0} - off ? ~uint64_t{0} : frameStart + off;
}

uint32_t luma(uint32_t c)
{
    const uint32_t r = c & 0xFFu, g = (c >> 8) & 0xFFu, b = (c >> 16) & 0xFFu;
    const uint32_t y = (299u * r + 587u * g + 114u * b + 500u) / 1000u;
    return (c & 0xFF000000u) | (y << 16) | (y << 8) | y;
}
} // namespace

uint8_t VidHDCard::slotRomRead(uint8_t low8)
{
    // AppleWin 6c579da5bd94, VidHD.cpp InitializeIO(): IORead is the
    // IOReadCx handler (Memory.h RegisterIoHandler), not IOReadC0.
    uint8_t value;
    return peekSlotRom(low8, value) ? value : openBus();
}

bool VidHDCard::peekSlotRom(uint8_t low8, uint8_t& out) const
{
    switch (low8) {
        case 0: out = 0x24; return true;
        case 1: out = 0xEA; return true;
        case 2: out = 0x4C; return true;
        default: return false;
    }
}

uint32_t VidHDCard::colourTable(int index, bool grey)
{
    const int i = std::clamp(index, 0, 17);
    return argb1555(grey ? kColourGsGray[i] : kColourGs[i]);
}

const uint32_t* VidHDCard::iigsLoResPalette()
{
    // [C] `ColorIndex_ColorTable_GS`'s first sixteen: firmware 1.15
    // `DrawVideo` va 0x40c7f0-0x40c868 — in the IIGS Video Mode, with the
    // Hi-Res mono flag clear, each lo-res nibble indexes this table (va
    // 0x4264f8), 7 dots × 2 per nibble; the HDTV modes take another path (va
    // 0x40d598). The IIgs's lo-res colours ARE its sixteen colour numbers
    // ([B] IIgs HW Ref).
    static const auto table = [] {
        struct T { uint32_t c[16]; } t{};
        for (int i = 0; i < 16; ++i) t.c[i] = argb1555(kColourGs[i]);
        return t;
    }();
    return table.c;
}

void VidHDCard::onPowerCycle()
{
    screenColor_ = 0xF0;
    newVideo_ = borderColor_ = shadow_ = monoColor_ = langSel_ = stateReg_ = 0;
    pauseMask_ = 0x01;
    panelText_ = kNoPanelText;
    restartBeamRecord();
}

void VidHDCard::restartBeamRecord()
{
    restartScreenRecord();
    restartBorderRecord();
}

void VidHDCard::restartScreenRecord()
{
    screenLog_.clear();
    baseScreen_ = screenColor_;
    basePanelText_ = panelText_;
}

void VidHDCard::restartBorderRecord()
{
    borderLog_.clear();
    baseBorder_ = borderColor_;
}

void VidHDCard::record(std::deque<Store>& log, uint8_t& base, uint8_t value)
{
    const uint64_t now = busVideoAccessCycle();
    // A clock that went back without a time-jump notice (a test resetting
    // the counter): the record describes a timeline that is gone.
    if ((!screenLog_.empty() && now < screenLog_.back().cycle) ||
        (!borderLog_.empty() && now < borderLog_.back().cycle))
        restartBeamRecord();
    log.push_back({ now, value });
    while (log.size() > 1 &&
           (now - log.front().cycle > kBeamKeepCycles || log.size() > kBeamCap)) {
        base = log.front().value;
        log.pop_front();
        if (&log == &screenLog_) basePanelText_ = kNoPanelText;
    }
}

void VidHDCard::screenAt(uint64_t frameStart, int line, uint8_t& screen, uint8_t& panelText) const
{
    if (frameStart == kLatestFrame) { screen = screenColor_; panelText = panelText_; return; }
    const uint64_t c = lineCycle(frameStart, line);
    const auto it = std::upper_bound(screenLog_.begin(), screenLog_.end(), c,
        [](uint64_t v, const Store& s) { return v < s.cycle; });
    if (it == screenLog_.begin()) { screen = baseScreen_; panelText = basePanelText_; return; }
    screen = (it - 1)->value;
    panelText = kNoPanelText;   // a program's $C022 replaced the phosphor
}

uint8_t VidHDCard::borderAt(uint64_t frameStart, int line) const
{
    if (frameStart == kLatestFrame) return borderColor_;
    const uint64_t c = lineCycle(frameStart, line);
    const auto it = std::upper_bound(borderLog_.begin(), borderLog_.end(), c,
        [](uint64_t v, const Store& s) { return v < s.cycle; });
    return it == borderLog_.begin() ? baseBorder_ : (it - 1)->value;
}

bool VidHDCard::textColoursAt(uint64_t frameStart, int line, uint32_t& fg, uint32_t& bg) const
{
    uint8_t screen = 0, pt = kNoPanelText;
    screenAt(frameStart, line, screen, pt);
    const int text = pt != kNoPanelText ? pt : screen >> 4;
    const int back = screen & 0x0F;
    if (text == 15 && back == 0) return false;   // the default: plain text
    fg = colourTable(text, grey());
    bg = colourTable(back, grey());
    return true;
}

uint32_t VidHDCard::borderColourAt(uint64_t frameStart, int line) const
{
    const int idx = borderAt(frameStart, line) & 0x0F;
    return idx ? colourTable(idx, grey()) : 0;
}

pom2::CardVideoSource::BorderGeometry VidHDCard::borderGeometry(bool cardPicture) const
{
    // [B] Brooks 2018 (the prototype): "VidHD expands the border width from
    // 6 bus cycles to 10. This results in 40 visible Apple II cycles + 20
    // active border cycles which covers the entire 1920 width"; "scales
    // 200-line AppleII video to 1000 lines, with 40-line borders top & btm".
    // So Wide Borders = Yes: 10 cycles a side for 40 of picture, 40 lines for
    // 1000. [F] Wide Borders = No is taken as the 6 cycles he names as the
    // width before the expansion; [F] the 192-line Apple modes as 960 HDMI
    // lines (5 a line, as SHR) centred in 1080: 60 lines a side; [F] that
    // firmware 1.15 still draws the prototype's geometry. Settled by: an
    // HDMI capture of a //e with a VidHD in TEXT and in SHR, both Wide
    // Borders settings.
    BorderGeometry g;
    g.side = (prefs_.wideBorders ? 10.0f : 6.0f) / 40.0f;
    g.top  = cardPicture ? 40.0f / 1000.0f : 60.0f / 960.0f;
    return g;
}

pom2::CardVideoSource::AppleModeRules VidHDCard::appleModeRules() const
{
    using pom2::vidhd::Monochrome;
    using pom2::vidhd::VideoMode;
    // $C021 bit 7 is the panel's "Hi-Res and DHGR" flag ([C] firmware 1.15,
    // VidHDPreferences.h monochromeFlag): mono HGR and DHGR, and in the IIGS
    // Video Mode lo-res off the colour table (va 0x40c800 → 0x40d598, the
    // HDTV modes' path: POM2's own lo-res).
    const bool hiResMono = prefs_.monochrome == Monochrome::HiResAndDhgr ||
                           pom2::vidhd::monochromeFlag(monoColor_);
    AppleModeRules r;
    r.grey       = grey();
    r.monoDouble = dhgrMonochrome() || hiResMono || prefs_.monochrome != Monochrome::No;
    r.monoHiRes  = hiResMono;
    r.crispMixedText = pom2::vidhd::mixedBandCrisp(prefs_.videoMode, /*tinted=*/false);
    r.loResPalette = prefs_.videoMode == VideoMode::Iigs && !hiResMono ? iigsLoResPalette() : nullptr;
    return r;
}

void VidHDCard::setPanelTextColour(int index)
{
    index = std::clamp(index, 0, 17);
    if (index >= 16) {
        panelText_ = static_cast<uint8_t>(index);
    } else {
        panelText_ = kNoPanelText;
        screenColor_ = static_cast<uint8_t>((index << 4) | (screenColor_ & 0x0F));
    }
    restartScreenRecord();
}

void VidHDCard::setPanelBackground(int index)
{
    screenColor_ = static_cast<uint8_t>((screenColor_ & 0xF0) | (std::clamp(index, 0, 15)));
    restartScreenRecord();
}

void VidHDCard::setPanelBorder(int index)
{
    // [C] `Video_Report` stores the border as (reg & $F0) | index.
    borderColor_ = static_cast<uint8_t>((borderColor_ & 0xF0) | (std::clamp(index, 0, 15)));
    restartBorderRecord();
}

void VidHDCard::onVideoSoftSwitchWrite(uint16_t addr, uint8_t value)
{
    // The broadcast also carries the Chat Mauve's switches; the card ignores
    // every address but its own. $C06E first: it is the one store a paused
    // card still hears ([C] firmware 1.15 `Video_Simulate`, header) — and
    // only with bit 0 set.
    if (addr == 0xC06E) {
        if (value & 0x01) pauseMask_ = value;
        return;
    }
    if (paused()) return;
    switch (addr) {
        case 0xC021: monoColor_ = value; break;
        case 0xC022:
            record(screenLog_, baseScreen_, value);
            screenColor_ = value;
            panelText_ = kNoPanelText;
            break;
        case 0xC029: newVideo_ = value; break;
        case 0xC02B: langSel_ = value; break;
        case 0xC034:
            record(borderLog_, baseBorder_, value);
            borderColor_ = value;
            break;
        case 0xC035: shadow_ = value; break;
        case 0xC068: stateReg_ = value; break;
        default: break;
    }
}

void VidHDCard::paintPicture(uint32_t* dst, uint32_t /*lit*/, uint32_t dark,
                             uint64_t /*emuCycles*/, double /*cpuHz*/) const
{
    // A colour picture: the monitor's phosphor colour does not apply, and
    // nothing blinks.
    const uint8_t* aux = auxRam();
    if (!aux) {
        std::fill(dst, dst + kPictureWidth * kPictureHeight, dark);
        return;
    }
    const bool toGrey = grey();
    // The scan-line gap: the last of each line's five rows, p − ((p >> s) &
    // m) as the firmware's DrawVideo computes it (VidHDPreferences.h).
    const pom2::vidhd::ScanLines gapLevel = prefs_.scanLines;
    uint32_t row[kPictureWidth];
    uint32_t gapRow[kPictureWidth];
    for (int y = 0; y < kShrLines; ++y) {
        // NTSC.cpp:1872-1887 — SCB, palette, then the line's 160 bytes.
        const uint8_t scb = aux[kScbBase + y];
        const uint8_t* pal = aux + kPaletteBase + (scb & 0x0F) * 32;
        const uint8_t* src = aux + kPixelBase + y * kBytesPerLine;
        const auto color = [pal](int idx) {
            return rgb12(pal[idx * 2], pal[idx * 2 + 1]);
        };
        if (!(scb & 0x80)) {
            // 320 mode (pom2gs VGC.cpp drawShrLine): high nibble first, each
            // dot doubled. Colour fill (SCB bit 5): index 0 repeats the
            // previous dot's colour. The colour a fill line STARTS from is the
            // IIgs VGC's — [D] MAME apple2video.cpp:1070-1077 @ mame0289, relaying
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
            for (int b = 0; b < kBytesPerLine; ++b) {
                const uint8_t v = src[b];
                for (int half = 0; half < 2; ++half) {
                    const int idx = half ? (v & 0x0F) : (v >> 4);
                    const uint32_t c = (fill && idx == 0) ? last : color(idx);
                    last = c;
                    row[b * 4 + half * 2]     = c;
                    row[b * 4 + half * 2 + 1] = c;
                }
            }
        } else {
            // 640 mode: four 2-bit dots, MSB pair first, each column of four
            // from its own palette quarter: 8, 12, 0, 4 ([B] Apple IIgs
            // Hardware Reference p. 96; [D] AppleWin VidHD.cpp:152-168
            // @ d3c98bae agrees, MAME apple2video.cpp @ e1479b7a does not).
            static constexpr int kOff[4] = { 8, 12, 0, 4 };
            for (int b = 0; b < kBytesPerLine; ++b) {
                const uint8_t v = src[b];
                for (int d = 0; d < 4; ++d)
                    row[b * 4 + d] = color(kOff[d] + ((v >> ((3 - d) * 2)) & 0x03));
            }
        }
        // HDTV Black & White: the picture's BT.601 luminance ([F] the card's
        // grey for SHR — `ColorModel_aacolorGray` exists, its SCB-palette
        // path was not traced; its text table tracks the same luminance —
        // kColourGsGray). $C021 bit 7 does not reach SHR ([C], header).
        if (toGrey)
            for (uint32_t& c : row) c = luma(c);
        for (int x = 0; x < kPictureWidth; ++x)
            gapRow[x] = pom2::vidhd::scanLineGap(gapLevel, row[x]);
        uint32_t* out = dst + static_cast<std::size_t>(y) * kRowsPerLine * kPictureWidth;
        for (int r = 0; r + 1 < kRowsPerLine; ++r)
            std::copy(row, row + kPictureWidth, out + r * kPictureWidth);
        std::copy(gapRow, gapRow + kPictureWidth, out + (kRowsPerLine - 1) * kPictureWidth);
    }
}

void VidHDCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), kMagic, kMagic + 4);
    out.push_back(kVersion);
    out.push_back(screenColor_);
    out.push_back(newVideo_);
    out.push_back(borderColor_);
    out.push_back(shadow_);
    out.push_back(monoColor_);
    out.push_back(langSel_);
    out.push_back(stateReg_);
    out.push_back(pauseMask_);
    out.push_back(panelText_);
}

bool VidHDCard::isVersion2Blob(const uint8_t* data, std::size_t len)
{
    return data && len == kV2Bytes && std::equal(kMagic, kMagic + 4, data) && data[4] == 2;
}

void VidHDCard::appendVersion2Blob(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), kMagic, kMagic + 4);
    out.push_back(2);
    out.push_back(screenColor_);
    out.push_back(newVideo_);
    out.push_back(borderColor_);
    out.push_back(shadow_);
}

void VidHDCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // Foreign, unknown or short blobs are refused whole (SlotPeripheral.h);
    // so is a v3 blob no card could have written (a pause mask with bit 0
    // clear, a panel colour that is not a phosphor).
    if (!data || len < kV2Bytes) return;
    if (!std::equal(kMagic, kMagic + 4, data)) return;
    const uint8_t version = data[4];
    if (version != 1 && version != 2 && version != kVersion) return;
    if (version == kVersion &&
        (len < kV3Bytes || !(data[12] & 0x01) ||
         (data[13] != kNoPanelText && data[13] != kGreenP31 && data[13] != kAmberP3)))
        return;
    screenColor_ = data[5];
    // v1 (v0.9.7) powered $C022 up at 0 and never painted it, so a program
    // that left it alone saved 0 — black on black today. That 0 meant
    // "untouched": the IIgs power-on value is $F0.
    if (version == 1 && screenColor_ == 0) screenColor_ = 0xF0;
    newVideo_    = data[6];
    borderColor_ = data[7];
    shadow_      = data[8];
    // v1 and v2 knew nothing else: the rest at its power-on value.
    monoColor_ = langSel_ = stateReg_ = 0;
    pauseMask_ = 0x01;
    panelText_ = kNoPanelText;
    if (version == kVersion) {
        monoColor_ = data[9];
        langSel_   = data[10];
        stateReg_  = data[11];
        pauseMask_ = data[12];
        panelText_ = data[13];
    }
    restartBeamRecord();
}
