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
// The Apple DMP's guide names VT and says nothing of the unit: on it GS stays
// unknown and VT a carriage return. [F] Settled by: a real DMP.
// [F] The line the head is on is taken as its distance from the top of form
// over the current spacing, and a form keeps the length it was loaded with; the
// real unit counts lines, so a change of spacing mid-form moves both. Settled
// by: ESC B then FF on a real printer.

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
    return model_ == IwModel::ImageWriterII || model_ == IwModel::ImageWriterI || isProwriter();
}

bool ImageWriter::isProwriter() const
{
    return model_ == IwModel::Prowriter8510A || model_ == IwModel::NecPc8023A;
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
    if (vfuPhase_ == 1) {
        if (vfuLoad_.empty() && model_ == IwModel::ImageWriterI && (ch & 0x7F) == '0') {
            vfuCancel();                               // GS 0: the default,
            setTopOfForm();                            // and the TOF is here
            return true;
        }
        vfuKey_   = static_cast<uint8_t>(ch & 0x7F);
        vfuPhase_ = 2;
        return true;
    }
    if (vfuPhase_ == 2) {
        const uint8_t channels = vfuKey_ & 0x3F;
        const bool    first    = vfuLoad_.empty();
        const size_t  most     = two ? 97 : 96;        // [C] $384D; [B] p. 64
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
        return false;
    }
    const double ls = std::fabs(lineSpacing_);
    vfuTable_ = vfuLoad_;
    pageHeightIn_ = vfuFormIn_ = static_cast<double>(vfuTable_.size()) * ls;
    const auto bof = std::find(vfuTable_.begin(), vfuTable_.end(), kBof);
    vfuSkipIn_ = bof == vfuTable_.end() ? 0.0
               : static_cast<double>(vfuTable_.end() - bof - 1) * ls;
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
        if (target >= rows && model_ == IwModel::ImageWriterI)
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
