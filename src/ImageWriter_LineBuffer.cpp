// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// ImageWriter_LineBuffer.cpp — the two things the ImageWriter II's print
// buffer makes observable, without a print buffer: CTRL-X (cancel the
// current line) and the DC1 / DC3 software select.
//
// [B] ImageWriter II Technical Reference (Apple, 1986) p. 84 (OCR): "No text
// is printed until a print command (such as a carriage return) is received
// or the buffer contains a full line of text. If any line of text contains
// the 'cancel current line' command shown in Table 6-3, that line is
// cancelled (that is, not printed)." "CONTROL-X cancels all text and
// unexecuted commands in the next line of text to be printed (the 'current
// line') in the print buffer ... Only the line containing the CONTROL-X is
// cancelled; all lines before and after the current line are printed."
// Print commands: CR, LF, FF (p. 82, switch A-7), and a full line (p. 62).
//
// POM2 lays the dots down as the bytes arrive, so the observable result is
// produced the other way round: at each line start the state a command
// inside the line could change is noted (LineState), and the band of paper
// the line can ink is copied before its first dot; CAN puts both back.
// A custom-character load (ESC - / ESC I) inside a cancelled line is not
// undone — the set is kept. [C] IW II ROM listing (github.com/RealDeuce/
// iw2analysis @ d05862c0): `ESC I` writes its glyphs into RAM $A200-$A85F
// as it parses ($318F-$31BB), `ESC -` / `ESC +` clear that RAM at parse
// ($317B / $317E), and CAN's line reset ($275D) touches neither.
//
// TWO READINGS of what else CAN undoes, not settled — the code keeps the
// first (cancelLine):
//   [B] TR p. 84: CAN "cancels all text and unexecuted commands" in the
//   current line — POM2 restores every setting noted at the line's start
//   (pitch, style, quality, switches, tabs, margins, page length...).
//   [C] IW II ROM (iw2analysis @ d05862c0): CTRL-X is `JMP $275D` ($37C8);
//   $275D-$27BA restores only the staged-record pointer ($AA3A ← $AA52,
//   dropping the line's queued print and feed records) and the horizontal
//   position ($AA26 ← $AA3C), and clears $AA5C / $AA44 (third-party trace,
//   agreeing). The commands store their state as they parse — pitch $AA5B,
//   quality $AA70/71 ($3121), switches $AA6A/6B ($302A-$3045), tabs $A9C0+,
//   page length $A8DA (ESC H) — and nothing restores them: "unexecuted"
//   would be only what lives in the record stream (motion, colour). Medium
//   confidence: it rests on what $275D does NOT touch.
// Settled by: `ESC E A B C CAN D E F CR` on a real ImageWriter II — DEF at
// elite (the ROM reading) or at pica (POM2's).
//   The other C. Itoh heads cancel the text only, and POM2 does so on them:
//   [B] ImageWriter User's Manual p. 56 (page image), "CONTROL-X does not
//   cancel control codes; it cancels only ordinary text"; 8510A manual p. 42
//   and NEC PC-8023A-C manual p. 39 (page images), a mode set before the CAN
//   "remains valid"; Apple DMP guide, reference card (text), "Cancel Current
//   Line (text only)". They lean towards the ROM reading for the II.
//
// DC1 / DC3 ([B] TR p. 88, Table 6-6, and p. 193): "Whether the printer
// responds to the software select and deselect commands is determined by
// software switch A-5 ... The default is for the printer not to respond";
// A-5 OPEN enables it (Table A-5). Deselected, "the DTR signal from the
// printer goes false" (and an XOFF is sent, p. 193): `selected()` is false,
// which ImageWriterSerialLink turns into both. "These commands are provided
// for use with systems that can be set to ignore the DTR signal": what such a
// system sends meanwhile is dropped, except the DC1 that reselects.
// [C] IW II ROM (iw2analysis @ d05862c0) $37CB-$37D4: DC3 acts only with
// $AA6A bit $10 (A-5) clear, then $0449 clears port A bit 5; while so
// deselected the byte consumer at $3C40-$3C49 dequeues each byte and loops
// back unless it is $11 (DC1) — the bytes are read and dropped ($37D2 sets
// flag $A2, which $3C12 / $3C29 test to enter $3C40; $042E-$0432 clear it on
// select; bytes re-read as uPD7807 code). [D] web-a2e
// citoh-printer.js:202-208 @ 345455a2 drops them too. [F] Not seen on a
// real printer. Settled by: DC3, text, DC1 sent with DTR ignored to a real
// ImageWriter II.

#include "ImageWriter.h"

#include <algorithm>
#include <cstring>

namespace pom2 {

namespace {
constexpr uint8_t kSwitchASoftSelectOff = 0x10;   // A-5, as in ImageWriter.cpp
// A-6, "automatic line feed when line is full". [B] ImageWriter II Technical
// Reference p. 34: "The default is for no line feed to be inserted"; p. 79:
// "if you send a long string of characters to the printer without any line
// feeds, each line of text overprints the previous line"; p. 83, on ESC R:
// "the excess characters print over other characters on the same line unless
// the 'automatic line feed when line is full' function is enabled". Set and
// cleared by `ESC D SP NUL` / `ESC Z SP NUL` (Table 5-16). POM2 and the
// GSport reference always fed; web-a2e does too — three emulators against
// the manual. `docs/audits/parite-imagewriter-2026-11-01.md`, constat 1.
constexpr uint8_t kSwitchALfWhenLineFull = 0x20;
/// The band a line can ink below its line start: the NLQ cell (18 rows at
/// 1/144 in), an underline on wire 9 (8/72 + 1/72), ESC t's shift — 12/72
/// covers them all.
constexpr double kLineBandIn = 12.0 / 72.0;
}

// A full line returns the carriage when the next character does not fit
// ([C] ImageWriter II ROM $298D, $2A78-$2AAA: the position plus the advance
// against the right bound, then the same byte again), not after the last one
// that did: 80 columns and a CR LF are one line. [B] MX-80 Type II manual p. 57
// (page image): 80 columns "and the following data is valid and printable".
// [A] The NEC PC-8023A the same: the printout in its manual for Apple users
// (archive.org pc-8023-a-c-printer-users-manual-for-apple-users, PDF pp. 47-49,
// page images, program and output): 288 characters at 12 cpi are three full
// lines, and the CR LF after them feeds once. [C] ImageWriter I ROM (8510B-APL.bin,
// SHA-1 1602786a) $0509-$0518: the same, the feed if A-6 is closed ($03FD). [F] DMP, 8510A.
// It only FEEDS when A-6 is set: [B] TR pp. 34 / 79 / 83, see
// kSwitchALfWhenLineFull; the default is overprinting. The Epson heads feed when
// auto LF is on ([B] the same page 57: "if AUTO FEED XT is at 'LOW' level, the
// paper is advanced one line"; [F] the FX and RX without it).
// Returns the advance of `ch` on the new line.
double ImageWriter::wrapFullLine(uint8_t ch, double advance)
{
    if (sound_) sound_->carriageReturn(curX_ - leftMargin_);
    curX_ = leftMargin_;
    const bool epson = modelProfile().lineage == IwLineage::EscP;
    if (epson ? autoFeedActive() : (switcha_ & kSwitchALfWhenLineFull) != 0) lineFeed();
    beginLine();
    if (!epsonLineWide_) return advance;
    // [B] ESC/P Reference, SO (text): one-line expanded "is canceled when the
    // buffer is full". This character is then as wide as the pitch.
    endEpsonLineWide();
    const double prop = glyphAdvance(ch);
    return (prop > 0.0 ? prop : 1.0 / actcpi_) + extraIntraSpace_;
}

void ImageWriter::beginLine()
{
    LineState& s = lineStart_;
    s.curX = curX_; s.curY = curY_;
    s.cpi = cpi_; s.actcpi = actcpi_; s.columnCpi = columnCpi_;
    s.extraIntraSpace = extraIntraSpace_; s.hmi = hmi_; s.lineSpacing = lineSpacing_;
    s.leftMargin = leftMargin_; s.topMargin = topMargin_;
    s.bottomMargin = bottomMargin_; s.pageHeight = pageHeightIn_;
    s.formTop = formTopAbs_;
    std::copy(std::begin(horiztabs_), std::end(horiztabs_), s.tabs);
    s.style = style_; s.printRes = printRes_; s.color = color_;
    s.switcha = switcha_; s.switchb = switchb_; s.numTabs = numHorizTabs_;
    s.verticalDot = verticalDot_; s.customFont = customFont_;
    s.definedUnit = definedUnit_; s.quality = quality_;
    s.crBeforeLf = crBeforeLf_; s.mouseText = mouseText_;
    s.guestA8 = guestA8_;
    lineInked_ = false;          // the band is copied on the line's first dot
    lineBand_.clear();
    lineGlyphMark_ = glyphTap_ ? glyphTap_->size() : 0;
}

void ImageWriter::noteLineInk()
{
    lineInked_ = true;
    sheetInked_ = true;
    // On the sheet under the head (the band's part on a sheet above, after
    // a reverse feed across a perforation, is not kept: CAN restores it only
    // on this sheet).
    // From one dot row above: a round dot reaches half a wire past its cell.
    const double ys = lineStart_.formTop + lineStart_.curY - sheetTopAbs_;
    const int y0 = std::clamp(static_cast<int>((ys - 1.0 / 72.0) * dpi_), 0, current_.h);
    const int y1 = std::clamp(static_cast<int>((ys + kLineBandIn) * dpi_) + 1,
                              0, current_.h);
    lineBandY0_ = y0;
    lineBandSheet_ = sheetTopAbs_;
    const auto* from = current_.pix.data() + static_cast<size_t>(y0) * current_.w;
    lineBand_.assign(from, from + static_cast<size_t>(y1 - y0) * current_.w);
}

void ImageWriter::cancelLine()
{
    // The ink: the band as it was before the line's first dot.
    if (lineInked_ && !lineBand_.empty() && lineBandSheet_ == sheetTopAbs_) {
        std::memcpy(current_.pix.data() + static_cast<size_t>(lineBandY0_) * current_.w,
                    lineBand_.data(), lineBand_.size());
        ++revision_;
    }
    // The II's unexecuted commands: every setting back to the line's start
    // ([B] TR p. 84; the ROM restores less — see the head of this file).
    const LineState& s = lineStart_;
    curX_ = s.curX; curY_ = s.curY; formTopAbs_ = s.formTop;
    if (model_ == IwModel::ImageWriterII) {
        cpi_ = s.cpi; actcpi_ = s.actcpi; columnCpi_ = s.columnCpi;
        extraIntraSpace_ = s.extraIntraSpace; hmi_ = s.hmi; lineSpacing_ = s.lineSpacing;
        leftMargin_ = s.leftMargin; pageHeightIn_ = s.pageHeight;
        std::copy(std::begin(s.tabs), std::end(s.tabs), horiztabs_);
        style_ = s.style; printRes_ = s.printRes; color_ = s.color;
        switcha_ = s.switcha; switchb_ = s.switchb; numHorizTabs_ = s.numTabs;
        verticalDot_ = s.verticalDot; customFont_ = s.customFont;
        definedUnit_ = s.definedUnit; quality_ = s.quality;
        crBeforeLf_ = s.crBeforeLf; mouseText_ = s.mouseText;
        guestA8_ = s.guestA8;
        updateSwitch();              // the charset map and B-6 from the switches
        topMargin_ = s.topMargin; bottomMargin_ = s.bottomMargin;
    } else if (leftMargin_ != s.leftMargin) {
        curX_ = leftMargin_;     // the new margin stands
    }
    if (glyphTap_ && glyphTap_->size() > lineGlyphMark_) glyphTap_->resize(lineGlyphMark_);
    if (trace_) traceEvent("CAN  the current line cancelled");
    beginLine();                 // what follows is a fresh current line
}

bool ImageWriter::softSelectByte(uint8_t raw)
{
    if (switcha_ & kSwitchASoftSelectOff) return false;   // A-5 closed: deaf
    const uint8_t c = static_cast<uint8_t>(raw & 0x7F);
    if (c == 0x13 && !softDeselected_) { softDeselected_ = true;  return true; }
    if (c == 0x11 &&  softDeselected_) { softDeselected_ = false; return true; }
    return false;
}

} // namespace pom2
