// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// ImageWriter_CItoh.cpp — what the C. Itoh heads do not share: the vertical
// format unit (GS … RS, VT, US n) and the 8510A / NEC PC-8023A commands Apple
// dropped.
//
// The electronic vertical format unit (EVFU). Two bytes a form line, the first
// holding six channels: 1 = top of form, 1 + 2 = bottom of form, 2-6 = tabs.
//   [B] ImageWriter User's Manual, Part I (archive.org h42_ImageWriter_Users_
//   Manual) pp. 59-65; pp. 60, 63-65 on the page images: "CONTROL-] A@ …
//   C@ … A@ CONTROL-^", "Text fills the page until it reaches the line
//   identified as the BOF", "Vertical tabbing works by counting lines",
//   default "a B tab every six lines", a tab not in the rest of the structure
//   "advances the paper to the BOF line", GS 0 = default and TOF here. p. 51
//   (text): ESC c keeps the vertical tabs.
//   [B] C. Itoh 8510A Users Manual (Nov 1982) pp. 41-43 (page images), 44-46
//   (text); NEC PC-8023A-C manual pp. 38-43 (p. 41 on the page image): the
//   same table, sent from TOF to TOF; anything else cancels the load and
//   brings the default format back. A channel with no stop below feeds to
//   the next top of form.
//   [C] ImageWriter II ROM (RealDeuce/iw2analysis @ d05862c0, $37D7-$38BB,
//   its $50/$58/$5D and $10 bytes re-read as uPD7807 code): the same load,
//   in no ImageWriter II manual read, and nothing of it prints. It sets the form length
//   (rows x line spacing, over one inch) and the lines skipped after the BOF
//   line; no command goes to a channel. VT ($37A4) feeds 2/144 inch, and US n
//   with bit 4 clear ($3778) 2^(n-1)/144 for n = 1-6.
//   [B] Apple Dot Matrix Printer User's Manual Part I (1983) pp. 59, 61, 82
//   (page images), 56-58 (text): the ImageWriter's unit, without GS 0; at most
//   66 or 72 lines (SW1-4), "extra commands will be ignored".
// A form is counted in lines: setLineSpacing below. The NEC keeps its top of
// form "even if the programmable line spacing has been changed" ([B] PC-8023A-C
// manual for Apple users § 2.19 p. 34, text).

#include "ImageWriter.h"

#include <algorithm>
#include <cmath>

namespace pom2 {

namespace {
constexpr int kDefaultTabEvery = 6;     // channel 2, every sixth line
constexpr uint8_t kTof = 0x01, kBof = 0x03;
}

/// The heads whose manual (or ROM) documents the format unit.
bool ImageWriter::hasVfu() const
{
    return model_ == IwModel::ImageWriterII || model_ == IwModel::ImageWriterI ||
           model_ == IwModel::AppleDMP || isProwriter();
}

/// ESC A / B / T, `inches` > 0 or 0 (T00). A head that counts its form in lines
/// keeps the line it is on, and the form's inches follow the spacing:
///   [B] ImageWriter manual Part I p. 48 (page image): the pitch "will change
///   the number of inches of paper fed by each press of the FORM FEED button";
///   p. 63: "the whole format expands or contracts accordingly". DMP manual
///   pp. 45, 61 (page images): the same. 8510A manual (Nov 1982) p. 41 (page
///   image): "The actual length depends on the selected LF pitch", 66 lines.
void ImageWriter::setLineSpacing(double inches)
{
    lineSpacing_ = std::copysign(inches, lineSpacing_);
    if (inches <= 0.0 || (model_ != IwModel::ImageWriterI && model_ != IwModel::AppleDMP &&
                          model_ != IwModel::Prowriter8510A)) return;
    const double k = inches / formLineIn_;
    formLineIn_ = inches;
    formTopAbs_ += curY_ * (1.0 - k);                  // the head does not move
    curY_ *= k;
    lineStart_.formTop += lineStart_.curY * (1.0 - k);  // for a CTRL-X
    lineStart_.curY *= k;
    for (double* v : { &pageHeightIn_, &vfuDefaultIn_, &vfuFormIn_, &vfuSkipIn_ }) *v *= k;
    updateSwitch();                                    // the margins
}

bool ImageWriter::isProwriter() const
{
    return model_ == IwModel::Prowriter8510A || model_ == IwModel::NecPc8023A;
}

/// The power-on switches where they differ from the ImageWriter II's.
void ImageWriter::olderHeadSwitches()
{
    if (modelProfile().lineage != IwLineage::CItoh || model_ == IwModel::ImageWriterII) return;
    // A-6 closed. [B] ImageWriter manual Part I p. 56 (page image): "Normally
    // the printer does feed a line of paper when the buffer is full". [B]
    // Grappler+ manual App. E p. 21 (page image): SW-1 "6 closed, 7 closed, 8
    // open" for the DMP, the NEC 8023 and the 8510A.
    switcha_ |= 0x20;
    // SW1-5 open as shipped: DC1 / DC3 heard. [B] NEC PC-8023A-C manual p. 34,
    // 8510A manual (Nov 1982) p. 17 (page images).
    if (isProwriter()) switcha_ &= static_cast<uint8_t>(~0x10);
    // SW2-1 as shipped: a slashed zero. [B] NEC manual p. 35 (page image).
    if (model_ == IwModel::NecPc8023A) switchb_ |= 0x01;
}

/// A-1..A-3, the language. [B] Code 2 (open, closed, open) is a second American
/// set on the ImageWriter I (manual Part I p. 44, text) and the DMP (pp. 40-41,
/// page images); it is Danish on the ImageWriter II.
int ImageWriter::charsetIndex() const
{
    const int n = switcha_ & 0x07;
    return n == 2 && (model_ == IwModel::ImageWriterI || model_ == IwModel::AppleDMP) ? 0 : n;
}

void ImageWriter::vfuDefault()
{
    vfuTable_.clear();
    vfuSkipIn_ = 0.0;
}

/// A reset has just set the switches' form length: that is the default format.
/// The ImageWriter I's `ESC c` keeps a loaded one.
void ImageWriter::vfuReset(bool softReset)
{
    vfuDefaultIn_ = pageHeightIn_;
    if (softReset && model_ == IwModel::ImageWriterI && !vfuTable_.empty()) {
        pageHeightIn_ = vfuFormIn_;
        updateSwitch();
        return;
    }
    vfuDefault();
}

void ImageWriter::vfuCancel()
{
    vfuPhase_ = 0;
    if (trace_) traceEvent("GS   vertical format refused");
    if (model_ == IwModel::ImageWriterII) return;      // the ROM just returns
    vfuDefault();
    pageHeightIn_ = vfuDefaultIn_;
    updateSwitch();
    // [C] ImageWriter I ROM $0CCB-$0CD8: GS itself sets the top of form, so it
    // stays there after a refused load, GS 0 included.
    if (model_ == IwModel::ImageWriterI) setTopOfForm();
}

void ImageWriter::vfuBegin()
{
    if (!hasVfu()) return;
    vfuPhase_ = 1;
    vfuLoad_.clear();
}

/// One byte of a GS … RS load; false = not part of it, take it as usual.
bool ImageWriter::vfuByte(uint8_t ch)
{
    const bool two = model_ == IwModel::ImageWriterII;
    const bool one = model_ == IwModel::ImageWriterI;
    if (vfuPhase_ == 1) {
        if (one && !(ch & 0x40)) {                     // [C] ROM $0D15; GS 0 is one of these
            vfuCancel();
            return true;
        }
        vfuKey_   = static_cast<uint8_t>(ch & 0x7F);
        vfuPhase_ = 2;
        return true;
    }
    if (vfuPhase_ == 2) {
        uint8_t channels = vfuKey_ & 0x3F;
        // [C] ImageWriter I ROM $0CE4-$0CFE: only "A" closes the form, any line with
        // channels 1 and 2 is the BOF, and the lines after it are stored blank.
        if (one && !vfuLoad_.empty() && channels != kTof) {
            const bool past = std::find(vfuLoad_.begin(), vfuLoad_.end(), kBof) != vfuLoad_.end();
            channels = past ? uint8_t{0} : (channels & kBof) == kBof ? kBof
                                         : static_cast<uint8_t>(channels & ~kTof);
        }
        const bool    first    = vfuLoad_.empty();
        const size_t  most     = two ? 97 : 96;        // [C] $384D; [B] p. 64
        const bool    dmp      = model_ == IwModel::AppleDMP;
        const size_t  dmpMost  = vfuDefaultIn_ > 11.5 * 6.0 * formLineIn_ ? 72 : 66;
        const bool bof = channels == kBof &&
                         std::find(vfuLoad_.begin(), vfuLoad_.end(), kBof) == vfuLoad_.end();
        vfuPhase_ = 1;
        if ((ch & 0x7F & (two ? 0x7F : 0x40)) != 0x40 || !(vfuKey_ & 0x40) ||
            (first && channels != kTof) ||
            ((channels & 1) && channels != kTof && !bof)) {
            vfuCancel();
        } else if (channels == kTof && !first) {
            const double form = static_cast<double>(vfuLoad_.size()) * std::fabs(lineSpacing_);
            if (form <= (two ? 1.0 + 1e-9 : 1e-9)) vfuCancel();
            else                                   vfuPhase_ = 3;
        } else if (dmp && vfuLoad_.size() >= dmpMost) {
            // The DMP ignores the extra lines (p. 61).
        } else if (vfuLoad_.size() >= most) {
            vfuCancel();
        } else {
            vfuLoad_.push_back(channels);
        }
        return true;
    }
    // After the closing TOF: RS, or the load is lost.
    vfuPhase_ = 0;
    if ((ch & 0x7F) != 0x1E) {
        if (two) return true;                          // the ROM ate it
        vfuCancel();
        return one;                                    // [C] eaten too: ROM $0D07-$0D0C
    }
    const double ls = std::fabs(lineSpacing_);
    vfuTable_ = vfuLoad_;
    pageHeightIn_ = vfuFormIn_ = static_cast<double>(vfuTable_.size()) * ls;
    const auto bof = std::find(vfuTable_.begin(), vfuTable_.end(), kBof);
    vfuSkipIn_ = bof == vfuTable_.end() ? 0.0
               : static_cast<double>(vfuTable_.end() - bof - 1) * ls;
    // The line of the load is line 1. [A] The NEC's own printout, program and
    // output (PC-8023A-C User's Manual for Apple Users, archive.org, PDF pp. 45,
    // 55-56): the tabs fall 5, 7, 7, 7, 7, 2 and 31 lines apart. [B] ImageWriter I
    // manual p. 90 (page image): the load's A@ "Sets top of form (TOF)". [F] 8510A, DMP.
    if (!two) setTopOfForm();
    updateSwitch();
    if (trace_) traceEvent("RS   vertical format: %d lines", static_cast<int>(vfuTable_.size()));
    beginLine();
    return true;
}

/// Feed to the next stop of a channel, in the feed's direction.
void ImageWriter::vfuFeed(int channel)
{
    const double ls = std::fabs(lineSpacing_);
    if (ls < 1e-9) return;
    const bool   reverse = lineSpacing_ < 0.0;
    const int    rows = std::max(1, static_cast<int>(std::ceil(pageHeightIn_ / ls - 1e-6)));
    const int    row  = static_cast<int>(reverse ? std::ceil(curY_ / ls - 1e-6)
                                                 : std::floor(curY_ / ls + 1e-6));
    auto cell = [&](int r) -> uint8_t {
        if (!vfuTable_.empty())
            return r < static_cast<int>(vfuTable_.size()) ? vfuTable_[static_cast<size_t>(r)] : uint8_t{0};
        return r % kDefaultTabEvery == 0 ? 0x02 : 0x00;
    };
    auto stops = [&](int r) {
        const uint8_t c = cell(r);
        if (c == kBof) return channel == 1;
        return channel != 1 && ((c >> (channel - 1)) & 1) != 0;
    };
    int target = 0;
    if (reverse) {
        target = row - 1;
        while (target > 0 && !stops(target)) --target;
        if (target < 0) target = -rows;                // on the TOF: the form above
    } else {
        target = row + 1;
        while (target < rows && !stops(target)) ++target;
        if (target >= rows && !isProwriter())          // ImageWriter I p. 65, DMP p. 61
            for (int r = row + 1; r < rows; ++r)
                if (cell(r) == kBof) { target = r; break; }
        if (target >= rows) {
            if (sound_) sound_->paperFeed(std::max(0.0, pageHeightIn_ - curY_));
            newPage(true, false);
            return;
        }
    }
    const double move = (target - row) * ls;
    if (sound_) sound_->paperFeed(move);
    curY_ += move;
    normaliseForm();
    syncPaper(false);
}

void ImageWriter::verticalTab()
{
    if (model_ == IwModel::ImageWriterII) microFeed(2);
    else if (hasVfu())                    vfuFeed(2);
    else { curX_ = leftMargin_; return; }
    if (crBeforeLf_) curX_ = leftMargin_;
}

/// `US n` with bit 4 clear; true if it is a command on this head.
bool ImageWriter::usChannel(int n)
{
    if (n < 1 || n > 6 || !hasVfu()) return false;
    if (model_ == IwModel::ImageWriterII) microFeed(1 << (n - 1));
    else                                  vfuFeed(n);
    return true;
}

/// n/144 inch, in the feed's direction.
void ImageWriter::microFeed(int n)
{
    const double move = std::copysign(n / 144.0, lineSpacing_);
    if (sound_) sound_->paperFeed(move);
    curY_ += move;
    normaliseForm();
    syncPaper(false);
}

/// A count takes digits and spaces. [C] ImageWriter I ROM $0897-$08B7: any other
/// byte is eaten and ends the command; ESC L then goes to column 0 ($08D0).
bool ImageWriter::badCountByte(uint8_t ch)
{
    if (model_ != IwModel::ImageWriterI) return false;
    int digits = 0;
    switch (escCmd_) {
    case 's':                                         digits = 1; break;
    case 'T':                                         digits = 2; break;
    case 'L': case 'u': case 'R':                     digits = 3; break;
    case 'F': case 'G': case 'S': case 'V':           digits = 4; break;
    default: break;
    }
    const uint8_t c = ch & 0x7F;
    if (numParam_ >= digits || c == ' ' || (c >= '0' && c <= '9')) return false;
    const bool margin = escCmd_ == 'L';
    escCmd_ = 0;
    numParam_ = neededParam_ = 0;
    msb_ = (switchb_ & 0x20) ? 0 : 255;          // ESC V had raised it for its pattern byte
    if (margin) setLeftMarginColumn(0, columnCpi());
    return true;
}

/// The byte after CTRL-H. [C] ImageWriter I ROM $051D-$055D: it is the character to
/// overprint, and a control code there is eaten. [B] Manual Part I pp. 44-45: "You
/// can use only one CONTROL-H at a time".
bool ImageWriter::overstrikeByte(uint8_t ch)
{
    bsPending_ = false;
    if ((ch & 0x7F) < 0x20 || (ch & 0x7F) == 0x7F) return true;
    const double step = 1.0 / actcpi_;
    if (curX_ - step >= leftMargin_ - 1e-9) curX_ = std::max(leftMargin_, curX_ - step);
    return false;
}

void ImageWriter::keptPropDots()
{
    if (model_ == IwModel::ImageWriterI) extraIntraSpace_ = propDots_ / definedUnit_;
}

/// ESC L nnn, the left margin.
void ImageWriter::setLeftMarginColumn(int column, double cpi)
{
    const bool empty = curX_ == leftMargin_ && !lineInked_;
    // Margin columns are ZERO-based, and nnn IS the column count: "When
    // you turn the power on, your Apple ImageWriter II is set to start
    // each line of print as far left as the print head can travel. This
    // is called position 0 … The default value is 000", Table 5-2 gives
    // the ranges as 000-071 … 000-135, and the worked example is blunt —
    // "sets the left margin to the 36th character position (note that,
    // since the first character position is in column 0, the 36th
    // position is in column 35): PRINT CHR$(27);"L035"". POM2 subtracted
    // one, so every margin sat a whole character too far left and
    // `ESC L 000` produced a NEGATIVE one that clipped the first glyph.
    //
    // A margin off the paper goes back to column 000 (the ROM, below):
    // `ESC L 999` once put it 83" out and every page came out blank.
    // Columns count from position 0, the power-on home (kHomeX, Tech.
    // Ref. p. 59) — not from the paper edge: `ESC L 000`, the default
    // drivers send back, moved every line 1/4" left of where it printed.
    // [C] IW II ROM $30B6-$30E0: nnn >= 140, or at/past the right bound, RESETS it to column 000.
    leftMargin_ = kHomeX + column / cpi;
    if (column >= 140 || leftMargin_ >= rightMargin_) leftMargin_ = kHomeX;
    // [C] ImageWriter I ROM $08D3-$08EC: on an empty line the head goes to the new
    // margin, either way; with something on the line it stays until the return.
    if (model_ == IwModel::ImageWriterI ? empty : curX_ < leftMargin_) curX_ = leftMargin_;
}

// A stop of ESC ( or ESC ) that ends the list; `stop` is its place in inches.
// [B] 8510A manual p. 49 (page image): "If any error is made in the tab setting
// method, all tabs are automatically cleared", an over-long list included: the full
// rack then holds 0.0, no stop, and the rest of the list is still read.
// [C] ImageWriter I ROM $0958-$09E6: "clear every tab" is the return address, so a
// bad digit or terminator, stop 000, one past the edge, one before the last or a
// 33rd ends the command with no tab left, and what follows prints. ESC ) the same;
// against it, [B] its manual: "the whole command [is] ignored".
bool ImageWriter::tabListError(double stop, bool set)
{
    const bool iw1 = model_ == IwModel::ImageWriterI;
    if (!iw1 && (model_ != IwModel::Prowriter8510A || !set)) return false;
    const auto digit = [](uint8_t c) { return c >= '0' && c <= '9'; };
    bool bad = !digit(params_[0]) || !digit(params_[1]) || !digit(params_[2]) ||
               (params_[3] != ',' && params_[3] != '.');
    if (iw1)
        bad = bad || std::equal(params_, params_ + 3, "000") || stop >= rightMargin_ - 1e-9 ||
              (set && ((numHorizTabs_ && stop < horiztabs_[numHorizTabs_ - 1] - 1e-9) ||
                       (numHorizTabs_ == 31 && params_[3] == ',')));
    if (bad) { numHorizTabs_ = 0; return true; }
    if (!iw1 && numHorizTabs_ == 32) std::fill(std::begin(horiztabs_), std::end(horiztabs_), 0.0);
    return false;
}

// The letter after ESC on the 8510A and the NEC, before the common table.
// True = done, no parameter owed.
bool ImageWriter::prowriterEsc(uint8_t& ch)
{
    if (!isProwriter()) return false;
    // [B] 8510A § 13-1 p. 46 (text), NEC Apple supplement § 2.14: ESC [ prints
    // each character as it comes, ESC ] is logic seeking, the power-on mode.
    // It decides what BS and CAN do.
    if (ch == '[' || ch == ']') { incremental_ = ch == '['; return true; }
    if (model_ != IwModel::NecPc8023A) return false;
    // [B] NEC PC-8023A-C manual p. 50 (page image): ESC a-d select device 0-3,
    // no parameter. POM2 has one printer on the cable.
    if (ch >= 'a' && ch <= 'd') return true;
    // [B] Same page, and the Apple supplement p. 22 (page image): ESC 2
    // clears every horizontal tab.
    if (ch == '2') { numHorizTabs_ = 0; return true; }
    // [F] The other ASCII digits are in neither manual: ignored, and the text
    // after them prints. Settled by: the printer's ROM.
    if (ch == '1' || (ch >= '3' && ch <= '6')) return true;
    // [B] § 13(5), Apple supplement § 2.6: binary SOH..ACK insert dot spaces.
    // The 8510A § 7-11 uses ASCII.
    if (ch >= 1 && ch <= 6) ch = static_cast<uint8_t>('0' + ch);
    return false;
}

} // namespace pom2
