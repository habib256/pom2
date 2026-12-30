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

// ImageWriter_CustomChars.cpp — the ImageWriter II's downloadable character
// set (Technical Reference ch. 7), split out of ImageWriter.cpp (file-size
// ratchet). The parser hooks — ESC - / + / I / ' / * / $ and the load
// intercept in printCharInternal — stay in ImageWriter.cpp; this file owns
// the loading state machine and the drawing.

#include "ImageWriter.h"
#include "PrinterSoundSink.h"

#include <algorithm>

namespace pom2 {

namespace {
constexpr uint8_t kSwitchBEighthDataBit = 0x20;   // switch B-6, as in ImageWriter.cpp
}

// Everything the printer was in the middle of receiving, which `ESC c` and a
// power-off both abandon: a half-received command must not eat the start of
// the next job. Every parser has its collector here (ImageWriter, ESC/P,
// Diablo), and the standard font comes back with any ESC I dropped — the
// SET itself survives a reset and is lost at power-off (ch. 7).
void ImageWriter::abandonPendingInput()
{
    escSeen_ = fsSeen_ = false;
    vfuPhase_ = 0;
    escCmd_  = 0;
    numParam_ = neededParam_ = 0;
    epsonNeed_  = 0;
    epsonCount_ = 0;
    epsonListCmd_ = 0; epsonListChannel_ = false; epsonSkip_ = 0;
    diabloNeed_ = 0;
    diabloCmd_  = 0;
    customFont_ = 0;
    customLoad_ = CustomLoad::Off;
    bitGraph_.remBytes = 0;
    bitGraph_.readBytesColumn = 0;
    // A repeat run still owed would keep `busy()` asserted with nothing in
    // the input buffer to explain it. ESC V/U's deferred `msb_` restore is
    // owed with it: `ESC c` re-derives msb_ in updateSwitch(), but a power-off
    // does not, and left bit 7 masked for every byte of the next job.
    if (repeatRestoresMsb_)
        msb_ = (switchb_ & kSwitchBEighthDataBit) ? 0 : 255;
    repeatRemaining_   = 0;
    repeatPatPos_      = 0;
    repeatRestoresMsb_ = false;
}

void ImageWriter::clearCustomGlyphs()
{
    for (CustomGlyph& g : customGlyphs_) g = CustomGlyph{};
    customWide_ = model_ == IwModel::ImageWriterI;   // [C] its ROM, $02F3: 16 dots at power-on
}

// The ESC commands of ch. 7. The ImageWriter I has them too: [B] its manual,
// Part I ch. 5 pp. 65-68 (text); [C] its ROM (8510B-APL.bin, SHA-1 1602786a), table
// $06BF. The 8510A's manual lists none. [F] The DMP: its manual was not checked for them.
static bool hasCustomChars(IwModel m) { return m == IwModel::ImageWriterII || m == IwModel::ImageWriterI; }

void ImageWriter::execCustomCharEscape(uint8_t cmd)
{
    if (!hasCustomChars(model_)) return;
    switch (cmd) {
    case 0x2d: case 0x2b:                 // ESC - / ESC +  max 8 / 16 dots
        // "When you send the ESC - or ESC + control codes … any previously-
        // loaded custom characters are erased from memory". Their "8-bit
        // mode" (p. 97) is the LOAD's: [B] TR p. 36 / p. 86, the printer
        // "automatically changes to 8-bit mode when the escape-sequence
        // command sent to it uses 8-bit data; for example ... the commands
        // for down-loading a custom character set" — and switch B-6 exists
        // because that does not carry over to text: fetching a 160-239
        // character with ESC ' still needs "the ESC Z command ... to
        // recognize the eighth data bit" (pp. 45, 99). The load takes raw
        // bytes (feedCustomLoad runs before the text mask), so B-6 is left
        // alone; POM2 used to open it here, and every later Applesoft byte
        // (bit 7 set) then printed as high ASCII — $8D a glyph, not a CR.
        // [C] IW II ROM $317B / $317E (iw2analysis @ d05862c0, docs/rom-
        // command-map.md — a third party's trace): ESC - / ESC + pick the
        // load width, wait for the output, clear the custom RAM $A200-$A85F,
        // and touch no switch. [D] web-a2e citoh-printer.js:600-601 @
        // 345455a2 leaves it too.
        clearCustomGlyphs();
        customWide_ = (cmd == 0x2b);
        break;
    case 0x49: customLoad_ = CustomLoad::Key; break;   // ESC I  start loading
    case 0x27: customFont_ = 1; break;                 // ESC '  custom font
    case 0x2a: customFont_ = 2; break;                 // ESC *  high ASCII
    default: break;
    }
}

// ── Custom characters ([B] ImageWriter II Tech. Ref. ch. 7, pp. 94-98) ──
//
//   ESC - ESC I KEY1 WIDTH1 DATA1 … KEYn WIDTHn DATAn … CTRL-D
//
// KEY is the character replaced (32-126, or 160-239 with the 8-dot
// maximum); WIDTH a letter from Table 7-2 — A-P for 1-16 dots on wires 1-8,
// a-p on wires 2-9; then that many column bytes, bit 0 = top wire.
void ImageWriter::feedCustomLoad(uint8_t raw)
{
    switch (customLoad_) {
    case CustomLoad::Key:
        if (raw == 0x04) { customLoad_ = CustomLoad::Off; return; }   // CTRL-D
        customKey_  = raw;
        customLoad_ = CustomLoad::Width;
        return;
    case CustomLoad::Width: {
        const bool upper = raw >= 'A' && raw <= 'P';
        const bool lower = raw >= 'a' && raw <= 'p';
        if (!upper && !lower) {
            // Not a width code: the stream is garbled ("if a single
            // character is omitted or wrong, the whole result can become
            // garbled"). Stop loading rather than eat the rest of the job.
            customLoad_ = CustomLoad::Off;
            return;
        }
        // [C] ImageWriter I ROM $079F-$07A3: a width over the maximum ends it too.
        if (model_ == IwModel::ImageWriterI && !customWide_ && (raw & 0x1F) > 8) {
            customLoad_ = CustomLoad::Off;
            return;
        }
        customWidth_ = static_cast<uint8_t>(raw - (upper ? 'A' : 'a') + 1);
        customPos_   = 0;
        CustomGlyph& g = customGlyphs_[customKey_];
        g = CustomGlyph{};
        g.lowerWires = lower;
        customLoad_  = CustomLoad::Data;
        return;
    }
    case CustomLoad::Data: {
        // All WIDTH bytes are consumed whatever the maximum, so the framing
        // holds; columns past it are not kept.
        CustomGlyph& g = customGlyphs_[customKey_];
        const uint8_t maxW = customWide_ ? 16 : 8;
        if (customPos_ < maxW) g.cols[customPos_] = raw;
        if (++customPos_ >= customWidth_) {
            g.width = std::min(customWidth_, maxW);
            customLoad_ = CustomLoad::Key;
        }
        return;
    }
    case CustomLoad::Off:
        return;
    }
}

const ImageWriter::CustomGlyph* ImageWriter::customGlyphFor(uint8_t ch) const
{
    if (customFont_ == 0 || !hasCustomChars(model_)) return nullptr;
    // ESC * fetches the high-ASCII set with plain characters: "subtract 128
    // … and send the resulting standard ASCII character" (32-111 → 160-239).
    uint8_t code = ch;
    if (customFont_ == 2) {
        if (ch < 32 || ch > 111) return nullptr;
        code = static_cast<uint8_t>(ch + 0x80);
    }
    const CustomGlyph& g = customGlyphs_[code];
    // A key never given a shape prints its standard character.
    return g.width ? &g : nullptr;
}

double ImageWriter::customDotPitch() const
{
    // Custom characters "expand and contract with changes in character
    // pitch": a fixed pitch is eight dot columns per character (pica 80
    // dots/in, ultracondensed 136), a proportional one its defined unit.
    // Double width and condensed reach both through actcpi_.
    if ((style_ & kStyleProp) && definedUnit_ > 0)
        return (cpi_ / actcpi_) / static_cast<double>(definedUnit_);
    return 1.0 / (8.0 * actcpi_);
}

void ImageWriter::renderCustomGlyph(const CustomGlyph& g)
{
    // Wires are 1/72 in apart; wires 2-9 sit one wire lower than 1-8.
    const double dotW = customDotPitch();
    // Wire w of the 9-wire head is row w-1 of the cell; a half-height or
    // script cell maps the rows the way it maps a ROM glyph's (scriptCell).
    double dotH = 1.0 / 72.0;
    double top  = curY_;
    int    rowLimit = 9;
    scriptCell(top, dotH, rowLimit, 9);
    const int shift = g.lowerWires ? 1 : 0;
    const double inkW = (style_ & kStyleBold) ? dotW * 1.5 : dotW;
    int pins = 0;
    for (int x = 0; x < g.width; ++x) {
        for (int y = 0; y < 8 && y + shift < rowLimit; ++y) {
            if (!(g.cols[x] & (1u << y))) continue;
            ++pins;
            const double shear = (style_ & kStyleItalics) ? dotW * (7 - y) / 7.0 : 0.0;
            fillDots(curX_ + x * dotW + shear, top + (y + shift) * dotH, inkW, dotH, dotW, dotH);
        }
    }
    if (sound_ && pins) sound_->strike(std::min(pins, 9));
}

} // namespace pom2
