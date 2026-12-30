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

#include "Hd6845Crtc.h"

namespace pom2 {

uint8_t Hd6845Crtc::writeMask(int n)
{
    // [B] Hitachi HLN062 (1981) Table 1, PDF p. 169 (printed 168), page
    // image: every register width below, and READ only for R12-R17; R8 bits
    // 3-2 do not exist (0xF3); 0xFF is MAME's and harmless (R8 is
    // write-only). [D] MAME mc6845.cpp:236-251 @ dc524e15.
    switch (n) {
        case 0: case 1: case 2: case 3: case 8:  return 0xFF;
        case 4: case 6: case 7:                  return 0x7F;
        case 5: case 9: case 11:                 return 0x1F;
        case 10:                                 return 0x7F;
        case 12: case 14:                        return 0x3F;   // (d & 0x3f) << 8
        case 13: case 15:                        return 0xFF;
        default:                                 return 0x00;   // R16/R17 read-only
    }
}

void Hd6845Crtc::reset()
{
    // [B] Hitachi HD6845S, U70 data book (1985) p. 451, "Reset (RES)": "All
    //     the counters in the CRTC are cleared ... 3) Control registers in
    //     the CRTC are not affected and remain unchanged"; p. 463: "internal
    //     registers shown in Table 1 (R0-R17) are not affected by RES and
    //     remain unchanged". So the cursor address R14/R15 SURVIVES (and
    //     R16/R17, never strobed here). This class has no counters to clear.
    // [D] MAME mc6845.cpp:1020-1046 @ mame0289 zeroes the cursor, latch and
    //     light pen under its own "TODO: none of these should reset unless
    //     otherwise proven" — contradicted by the datasheet, not followed.
    // [F] The address register (AR) is not in R0-R17 and the datasheet does
    //     not say what RES does to it; it is cleared as MAME does. Nothing
    //     observes it: both Videx firmwares write AR before every access.
    latch_ = 0;
}

uint8_t Hd6845Crtc::registerRead() const
{
    // [B] Hitachi HLN062 (1981), HD6845S register descriptions, R12-R17:
    // display start and cursor are readable 14-bit addresses. The light-pen
    // address is read-only.
    // [A] Logon System, Amstrad CPC CRTC Compendium V1.11 (08.2026, text
    // layer) § 21.2.1 p. 246, CRTC 0 (HD6845S or UM6845, which its tests
    // cannot tell apart): R12-R17 read back, any other register "returns the
    // value 0", and only 5 bits of the register number count.
    switch (latch_) {
        case 12: case 13: case 14: case 15: case 16: case 17:
            return r_[latch_];
        default:
            return 0;
    }
}

void Hd6845Crtc::registerWrite(uint8_t v)
{
    // [B] The two high bits of R12, R14 and R16 are always 0: UMC Data Book
    //     1986 p. 5-23 (UM6845, listed with the HD6845S; text layer).
    // [B] The other widths: Hitachi HLN062 Table 1 p. 168 (page image), as in writeMask; [D] MAME
    // mc6845.cpp:218-280 @ dc524e15 the same. R16/R17 are read-only, R18/R19 (transparent
    // update address) do not exist on the HD6845S, R20-R31 decode nothing.
    if (latch_ >= kRegisters) return;
    const uint8_t mask = writeMask(latch_);
    if (!mask) return;
    r_[latch_] = static_cast<uint8_t>(v & mask);
}

double Hd6845Crtc::fieldRateHz(double charClockHz) const
{
    // [B] Hitachi HD6845S, U70 p. 456-457 (Fig. 8, Table 9) — in interlace
    //     sync & video mode the even field outputs the even raster addresses
    //     and the odd field the odd ones, so a field carries rasterCount()/2
    //     rasters of each character row; p. 460, Fig. 13 — each field has its
    //     own R5 adjust rasters, and an interlaced frame its half (dummy)
    //     raster. Interlace sync alone (R8 = x1, V = 0) scans every raster in
    //     each field. A field is therefore, in lines:
    //       non-interlace           (R4+1)·RN     + R5
    //       interlace sync          (R4+1)·RN     + R5 + 1/2
    //       interlace sync & video  (R4+1)·RN / 2 + R5 + 1/2
    //     The UltraTerm's 80x48 table (R0=122, R4=57, R5=1, R9=7, R8=3) gives
    //     262.5 lines, 59.98 Hz — the NTSC field rate a monitor locks to —
    //     where frameRateHz() gives MAME's 30.1 Hz two-field frame.
    // [A] The Compendium, CRTC 0: § 19.4.1 p. 204, R5 counts whole lines in
    //     every mode; § 19.5.2 pp. 206-207, with RN odd the rows alternate
    //     even and odd rasters, RN/2 a row on average; § 19.6.1, one extra
    //     line every second field, the 1/2 above.
    // [D] MAME mc6845.cpp:564-666 @ mame0289 calls update_cursor_state once
    //     per vertical cycle, i.e. once per FRAME in this mode; its opt-in
    //     m_interlace_fields (0b45ad90c8, mos8563 only) is the field count.
    const bool interlaced = (r_[8] & 0x01) != 0;
    const double rows = static_cast<double>((vertTotal() + 1) * rasterCount());
    const double lines = (interlaceAndVideo() ? rows / 2.0 : rows)
                       + static_cast<double>(vertAdjust())
                       + (interlaced ? 0.5 : 0.0);
    const double chars = static_cast<double>(horizTotal() + 1);
    if (horizTotal() == 0 || vertTotal() == 0 || lines <= 0.0 || chars <= 0.0)
        return 0.0;
    return charClockHz / (chars * lines);
}

double Hd6845Crtc::frameRateHz(double charClockHz) const
{
    // One frame = (R0+1) characters per line × ((R4+1) rows × rasterCount()
    // + R5 adjust) lines. rasterCount() carries the interlace adjust: +1
    // non-interlaced, +2 in interlace-and-video ([D] MAME mc6845.cpp:301-307,1213-1215 @ mame0289).
    // Without it the UltraTerm's 80x48 mode reported 33.9 Hz against MAME's
    // 30.1, skewing the cursor blink period by ~12 %.
    const double lines =
        static_cast<double>((vertTotal() + 1) * rasterCount() + vertAdjust());
    const double chars = static_cast<double>(horizTotal() + 1);
    if (horizTotal() == 0 || vertTotal() == 0 || lines <= 0.0 || chars <= 0.0)
        return 0.0;
    return charClockHz / (chars * lines);
}

bool Hd6845Crtc::cursorBlinkOn(uint64_t fieldIndex) const
{
    // [B] Hitachi HD6845S, U70 p. 454, Table 7 and its figure: "Blink Period"
    //     = light + dark under ONE brace, "16 or 32 Field Period"; the same
    //     drawing in HLN014 (HD46505R) Table 6-1 note 5 and Table 6-3. So a
    //     16-field blink is 8 fields lit and 8 dark: bit 3 (16) or bit 4 (32)
    //     of the FIELD counter.
    // [D] MAME mc6845.cpp:775-803 @ mame0289 toggles every 16/32 frames
    //     (the Motorola MC6845 sheet's Fig. 15 puts "16 or 32 Times Field
    //     Period" on the lit phase alone) — a different chip's drawing.
    // [B] Videx UltraTerm manual App. C § C.2 p. C.2 (page image): "the cursor
    //     will blink at 1/16th of the field rate", 1/32nd: a frequency, so
    //     again the full period.
    // [A] Measured on films of real BBC Micros (archive.org 10-basic-tape-1 at 296 s and
    //     1252 s, bbc-micro-for-primary-education at 526 s and 1011 s; 25 frames/s):
    //     8 frames lit, 8 dark, 0.64 s = 32 fields for light + dark, not 32 each. [C] MOS
    //     1.20 programs R10 bits 6-5 = 11 in every mode, R8 = 1, or 3 in MODE 7 (the 1011 s
    //     clip, by its font): fields are counted under both interlaces. The chip's
    //     maker is not shown; MODE 7's R4 / R9 follow the HD6845S rule (inferred).
    // [F] The 16-field setting was not filmed. The phase at field 0 (dark first,
    //     as MAME starts) is unknown and unobservable.
    switch (cursorMode()) {
        case 0:  return true;                              // steady
        case 1:  return false;                             // off
        case 2:  return ((fieldIndex >> 3) & 1u) != 0;     // 16-field period
        default: return ((fieldIndex >> 4) & 1u) != 0;     // 32-field period
    }
}

bool Hd6845Crtc::cursorVisible(int ra, uint16_t lineAddr, bool blinkOn,
                               int& cursorX) const
{
    // [D] MAME HD6845S check_cursor_visible, mc6845.cpp:568-591 @ dc524e15.
    if (!blinkOn || cursorOff()) return false;
    // [B] Hitachi HLN062, HD6845S block diagram: cursor compare uses MA0..MA13.
    const int column = (cursorAddress() + 0x4000 - lineAddr) & 0x3FFF;
    if (column >= horizDisplayed())
        return false;
    const int start = cursorStart();
    const int maxRas = rasterCount() - 1;   // mc6845.cpp:581 @ dc524e15, adjust included
    if (start > maxRas || start > cursorEnd()) return false;
    // [F] start > end: none here ([D] MAME). T. Seddon's 6845-tests README @ cb62b14d82 reads
    //     a real chip (type not named) as a flip-flop that would show a cursor. Settled
    //     by: R10 > R11 on a marked HD6845S.
    //     [B] HLN062 p. 171 (page image) forbids it: Ncstart <= Ncend <= Nr (Nr + 1 in
    //     interlace sync & video).
    // [B] Hitachi HLN062 p. 188 (page image), HD6845S against HD6845R: in interlace sync &
    // video "Cursor is displayed in both EVEN field and ODD field", every raster start..end.
    if (ra < start || ra > cursorEnd()) return false;
    cursorX = column;      // mc6845.cpp:857 @ dc524e15
    return true;
}

void Hd6845Crtc::saveState(std::vector<uint8_t>& out) const
{
    out.insert(out.end(), r_.begin(), r_.end());
    out.push_back(latch_);
}

bool Hd6845Crtc::loadState(const uint8_t* p, std::size_t len)
{
    if (!p || len < kStateBytes) return false;
    for (int n = 0; n < kRegisters; ++n)
        if (p[n] & static_cast<uint8_t>(~writeMask(n))) return false;
    if (p[kRegisters] > 0x1F) return false;
    for (int n = 0; n < kRegisters; ++n) r_[static_cast<std::size_t>(n)] = p[n];
    latch_ = p[kRegisters];
    return true;
}

} // namespace pom2
