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

#include "VidexVideotermCard.h"

#include <algorithm>
#include <cmath>

namespace {
// Snapshot blob: magic, version, bank quarter, CRTC state, VRAM. The ROMs
// never travel (SlotPeripheral.h contract).
constexpr uint8_t kMagic[4] = { 'V', 'D', 'X', 'T' };
constexpr uint8_t kVersion  = 1;
constexpr uint8_t kVersion8 = 2;   // the same, saved with 8-dot cells
constexpr std::size_t kHeader = 4 + 1 + 1;
constexpr std::size_t kBlobBytes =
    kHeader + pom2::Hd6845Crtc::kStateBytes + VidexVideotermCard::kVramBytes;
} // namespace

VidexVideotermCard::VidexVideotermCard(int slot) : slot_(slot)
{
    // MAME device_start (:359-365 @ dc524e15): VRAM zeroed. The EPROM region is
    // ROMREGION_ERASEFF (:45 @ dc524e15) until a dump is loaded.
    rom_.fill(0xFF);
    for (std::size_t i = 0; i < kCharSetBytes; ++i) charAlt_[i] = 0xFF;
}

bool VidexVideotermCard::loadFirmware(const std::vector<uint8_t>& bytes)
{
    if (bytes.size() != kRomBytes && bytes.size() != kRomBytes / 2) return false;
    rom_.fill(0xFF);
    std::copy(bytes.begin(), bytes.end(), rom_.begin());
    firmwareLoaded_ = true;
    return true;
}

void VidexVideotermCard::appendSessionIdentity(std::vector<uint8_t>& out) const
{
    out.push_back(1);
    out.push_back(altDerived_ ? 1 : 0);
    out.insert(out.end(), rom_.begin(), rom_.end());
    out.insert(out.end(), charNormal_.begin(), charNormal_.end());
    if (!altDerived_) out.insert(out.end(), charAlt_.begin(), charAlt_.end());
}

bool VidexVideotermCard::installSessionIdentity(const std::vector<uint8_t>& id)
{
    if (id.size() < 2 || id[0] != 1 || id[1] > 1 ||
        id.size() != 2 + kRomBytes + kCharSetBytes * (id[1] ? 1u : 2u)) return false;
    auto part = [&](std::size_t off, std::size_t n) {
        return std::vector<uint8_t>(id.begin() + static_cast<std::ptrdiff_t>(off),
                                    id.begin() + static_cast<std::ptrdiff_t>(off + n));
    };
    const std::size_t charsAt = 2 + kRomBytes;
    return loadFirmware(part(2, kRomBytes)) &&
           loadCharRoms(part(charsAt, kCharSetBytes),
                        id[1] ? std::vector<uint8_t>{} : part(charsAt + kCharSetBytes, kCharSetBytes));
}

bool VidexVideotermCard::loadCharRoms(const std::vector<uint8_t>& normal,
                                      const std::vector<uint8_t>& alternate)
{
    if (normal.size() != kCharSetBytes) return false;
    if (!alternate.empty() && alternate.size() != kCharSetBytes) return false;
    std::copy(normal.begin(), normal.end(), charNormal_.begin());
    if (alternate.empty()) {
        // [C] Stock character ROMs ad873ca47e09 / 4d03bd0934ab: all
        // 2,048 bytes are complements except +$7FF (normal $00, inverse
        // $02). The stock nine-raster display never reaches raster 15.
        for (std::size_t i = 0; i < kCharSetBytes; ++i)
            charAlt_[i] = static_cast<uint8_t>(~charNormal_[i]);
        altDerived_ = true;
    } else {
        std::copy(alternate.begin(), alternate.end(), charAlt_.begin());
        altDerived_ = false;
    }
    return true;
}

uint8_t VidexVideotermCard::deviceSelectRead(uint8_t low4)
{
    // a2videoterm.cpp:382-392 @ dc524e15 — the bank follows the address of EVERY
    // access; only an odd address reads the 6845 ([B] schematic V8010: RS = A0,
    // VidexVideotermCard.h). An even one is not a status register on this card.
    latchAddress(low4);
    if (low4 & 1) return crtc_.registerRead();
    return openBus();
}

void VidexVideotermCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    // [B] Videoterm schematic V8010 (Videx, 10 Aug 1980, page image): RS = A0,
    // /CS grounded, E = DEVICE SELECT inverted — even addresses are the 6845's
    // address register, odd ones its data register. The page latches (4013,
    // D = A2/A3) take the same clock with no R/W term, so a write moves the
    // bank like a read. [B] Videoterm manual p. 5-9 (page image) says it too:
    // by "PEEK" or "POKE", bits 2 and 3 "determine which page will be selected".
    // [D] MAME a2videoterm.cpp:399-411 @ dc524e15 decodes offsets 0 and 1 only;
    // the schematic wins. The v2.4 firmware uses $C0B0/$C0B1 and reads
    // $C0B0/4/8/C, so it cannot tell.
    if (low4 & 1) crtc_.registerWrite(v);
    else          crtc_.addressWrite(v);
    latchAddress(low4);
}

uint8_t VidexVideotermCard::slotRomRead(uint8_t low8)
{
    // [C] VideoTerm 2.4 (50 and 60 Hz), +$311: JMP $C800. Both slot
    // pages enter the expansion firmware whose first instruction is LDA $077B.
    return rom_[slotRomPage() + low8];   // [D] MAME a2videoterm.cpp:417-420 @ dc524e15: $300 always
}

uint8_t VidexVideotermCard::expansionRomRead(uint16_t offset)
{
    // [C] Both v2.4 ROMs call $C844 from the slot-page input entry (+$314).
    // a2videoterm.cpp:444-459 @ dc524e15.
    if (offset < 0x400) return rom_[offset];
    if (offset < 0x600)
        return vram_[static_cast<std::size_t>((offset & 0x1FF) + bank_)];
    return openBus();
}

void VidexVideotermCard::expansionRomWrite(uint16_t offset, uint8_t v)
{
    // [D] MAME a2videoterm.cpp:464-471 @ dc524e15 — only the VRAM window is writable.
    if (offset >= 0x400 && offset < 0x600)
        vram_[static_cast<std::size_t>((offset & 0x1FF) + bank_)] = v;
}

void VidexVideotermCard::onReset()
{
    // [B] Schematic V8010: RESET (pin 31) goes to the 6845 only; the page
    // latches' S and R are grounded, so the window stays on its bank. [D]
    // MAME's device_reset (:367-370 @ dc524e15) puts it back on bank 0: that is
    // the emulated machine's start, not the RESET key.
    crtc_.reset();
}

void VidexVideotermCard::onPowerCycle()
{
    // A cold boot kept the last screen and R0-R17: with the monitor switch
    // on the card, the picture from before power-off stayed up until the
    // firmware ran (bug hunt 2026-11-18). [F] real power-on VRAM is noise.
    vram_.fill(0);
    eightDots_ = false;
    bank_ = 0;       // [F] a 4013 powers up either way; the ROM selects a page
    crtc_ = {};
    onReset();
}

uint64_t VidexVideotermCard::crtcFrameAt(uint64_t emuCycles, double cpuHz) const
{
    // Fields, the blink's clock (Hd6845Crtc::fieldRateHz). [C] Videoterm 2.4 (50 and 60 Hz),
    // CRTC table +$0A1, has R8 = 0: the chip runs non-interlaced, a field is a frame.
    double hz = crtc_.fieldRateHz(kDotClockHz / cellWidth());
    if (!(hz > 0.0)) hz = 60.0;   // registers not programmed yet
    if (!(cpuHz > 0.0)) return 0;
    const double frames = std::floor(static_cast<double>(emuCycles) * hz / cpuHz);
    return frames > 0.0 ? static_cast<uint64_t>(frames) : 0;
}

void VidexVideotermCard::paintPicture(uint32_t* dst, uint32_t lit,
                                      uint32_t dark, uint64_t emuCycles,
                                      double cpuHz) const
{
    // The whole frame, the way [D] MAME's draw_scanline (mc6845.cpp, from
    // line 846 @ dc524e15) walks it: the display start address is latched at
    // the top, each character row covers rasterCount() rasters (R9+1; R9+2
    // in interlace sync & video), and the row address advances by R1
    // after the last raster of a row. Each raster is crtc_update_row
    // (a2videoterm.cpp:473-500 @ dc524e15). What lies outside R1 × R6 rows is black,
    // as outside the display-enable window of a real CRTC.
    const int cell = cellWidth(), width = pictureWidth();
    std::fill(dst, dst + width * kPictureHeight, dark);
    // [B] Schematic V8010: DISPEN (6845 pin 18) goes through U22 to gate the
    // video; Hitachi U70-A (1987) p. 179 (page image): R8 bits 5-4 = 11 stops
    // it. Both v2.4 ROMs write R8 = 0 ([C] table at +$A1).
    if (crtc_.displayOff()) return;

    const int rasters = crtc_.rasterCount();
    const int cols    = std::min(crtc_.horizDisplayed(), kColumns);
    const int rows    = crtc_.vertDisplayed();
    if (cols <= 0 || rows <= 0) return;

    const bool blink = crtc_.cursorBlinkOn(crtcFrameAt(emuCycles, cpuHz));
    uint16_t lineAddr = crtc_.startAddress();
    for (int row = 0; row < rows; ++row) {
        const int y0 = row * rasters;
        if (y0 >= kPictureHeight) break;
        for (int ra = 0; ra < rasters; ++ra) {
            const int y = y0 + ra;
            if (y >= kPictureHeight) break;
            int cursorX = -1;
            if (!crtc_.cursorVisible(ra, lineAddr, blink, cursorX)) cursorX = -1;
            uint32_t* p = dst + static_cast<std::size_t>(y) * width;
            const std::size_t glyphRow = static_cast<std::size_t>(ra & 0x0F);
            for (int i = 0; i < cols; ++i) {
                const uint8_t chr = vram_[static_cast<std::size_t>((lineAddr + i) & 0x7FF)];
                const auto& set = (chr & 0x80) ? charAlt_ : charNormal_;
                uint8_t data = set[static_cast<std::size_t>(chr & 0x7F) * 16 + glyphRow];
                uint32_t fg = lit, bg = dark;
                // [B] Schematic V8010: CURSOR goes through U22 to a 74LS86, an
                // XOR; manual p. 6-3 (page image): U-1 "allows the cursor to
                // flash on top of another character".
                if (i == cursorX) std::swap(fg, bg);
                // Bits 7..0 then bit 0 once more: `data = (data << 1) |
                // (data & 1)` shifts the low bit in behind itself.
                for (int j = 0; j < cell; ++j) {
                    *p++ = (data & 0x80) ? fg : bg;
                    data = static_cast<uint8_t>((data << 1) | (data & 1));
                }
            }
        }
        lineAddr = static_cast<uint16_t>((lineAddr + crtc_.horizDisplayed()) & 0x3FFF);
    }
}

void VidexVideotermCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), kMagic, kMagic + 4);
    out.push_back(eightDots_ ? kVersion8 : kVersion);
    out.push_back(static_cast<uint8_t>(bank_ / 512));
    crtc_.saveState(out);
    out.insert(out.end(), vram_.begin(), vram_.end());
}

void VidexVideotermCard::appendReplayWitness(std::vector<uint8_t>& out) const
{
    // The blob's head, then the VRAM as a digest (SlotPeripheral.h).
    out.push_back(static_cast<uint8_t>(bank_ / 512 | (eightDots_ ? 0x80 : 0)));
    crtc_.saveState(out);
    pom2::putReplayWitnessHash(out, vram_.data(), vram_.size());
}

void VidexVideotermCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    // Refuse a foreign, older or short blob WHOLE: nothing is applied until
    // every field has been validated (card_snapshot_contract P2/P3).
    if (!data || len < kBlobBytes) return;
    if (!std::equal(kMagic, kMagic + 4, data) || (data[4] != kVersion && data[4] != kVersion8)) return;
    const uint8_t bank = data[5];
    if (bank > 3) return;
    pom2::Hd6845Crtc crtc;
    if (!crtc.loadState(data + kHeader, pom2::Hd6845Crtc::kStateBytes)) return;
    crtc_ = crtc;
    bank_ = bank * 512;
    eightDots_ = data[4] == kVersion8;
    const uint8_t* v = data + kHeader + pom2::Hd6845Crtc::kStateBytes;
    std::copy(v, v + kVramBytes, vram_.begin());
}
