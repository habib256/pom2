// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// ImageWriter_Paper.cpp — the paper, apart from the form (2026-12-09).
//
// Until now a form WAS a sheet raster: a form feed ejected the sheet, the
// form length was clamped to the sheet, reverse feeds stopped at the sheet's
// top edge, and the top of form was always the sheet's top. The ImageWriter
// II separates them, and so does this file:
//
//   * the PAPER is a strip of sheets of the host's paper length, joined at
//     perforations (fanfold) or one sheet at a time (cut sheets). A sheet is
//     what the tray, the PNG, the PDF and the print history hold;
//   * the FORM is the guest's: its top (TOF) is a position on the strip,
//     set by `ESC v` and at power-on to the head's position, and its length
//     is `ESC H` / DIP SW1-4 / the paper. A form feed moves the paper to the
//     next TOF; it does not eject a sheet. A sheet leaves the platen when the
//     paper moves past its bottom perforation.
//
// [B] ImageWriter II Technical Reference (Apple, 1985), read on the OCR and
// the page images of an earlier pass: p. 61, ESC H nnnn "Set page length to
// nnnn/144 inch ... The range of nnnn is from 0001 to 9999", with one-inch
// mailing labels as its example; p. 69, ESC v "Sets TOF to current
// position", CTRL-L "Feeds paper to the next TOF"; Table A-1, "Top of form:
// Current position of print head" at power-on, Table A-2 "Unchanged" at
// ESC c; p. 25, the perforation skip "skips over the last half inch (3 lines
// at 6 lines per inch) of a page and the top half inch of the following
// page"; p. 73, "The performance of reverse line feeding is not guaranteed
// once the bottom edge of a form has left the forms tractor, or once a cut
// sheet has advanced past the pressure roller"; p. 74, the paper-out sensor:
// "when approximately 7/144 inch of paper remains, the Error Light comes on
// and the printer is deselected"; Owner's Manual p. 42: "When you run out of
// paper, the Error light comes on and the Select light goes out. ... After
// you add more paper, you can resume printing without losing any text. To
// resume printing, press the Select button".
//
// Coordinates: `curY_` stays relative to the current form's TOF (every
// parser's logic is written that way), `formTopAbs_` is that TOF on the
// strip, `sheetTopAbs_` the top edge of `current_`. The sheet above the
// head stays attached (`prev_`) so a reverse feed can still ink it.
// [F] How far back a reverse feed reaches before the tractor lets go: one
// sheet here, and a guest FORM FEED that crosses a perforation finishes the
// sheet it left. Settled by: reverse line feeds across a perforation on a
// real ImageWriter II with fanfold paper.

#include "ImageWriter.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace pom2 {

namespace {
// [B] TR p. 74: "approximately 7/144 inch of paper remains".
constexpr double kPaperOutWarnIn = 7.0 / 144.0;
// How far below the head a line reaches: the NLQ cell is 18 rows at 144 per
// inch (ImageWriterRom.h), 1/8 inch. Used only to decide when a line
// straddles a perforation; a line that reaches further (double height) is
// clipped at the sheet edge where it straddles.
constexpr double kLineReachIn = 18.0 / 144.0;
// [F] How long the sheet above stays attached for a reverse feed: until the
// head is an inch past the perforation. Settled by: reverse line feeds across
// a perforation on a real ImageWriter II with fanfold paper — and the TR
// p. 73 says only that the distance is "not guaranteed".
constexpr double kAttachedIn = 1.0;
}

// ── Sheets ───────────────────────────────────────────────────────────────

void ImageWriter::retireSheet(Page& sheet)
{
    if (trace_) {
        traceFlushRow();
        std::fprintf(trace_, "[%8.3f] PAGE sheet to the tray (head at %.2f\" x %.2f\", "
                     "%zu on the stack)\n", traceClock_, curX_, curY_, pages_.size());
    }
    // Two ceilings, one rule (oldest first, counted): the sheet count, and
    // the bytes those sheets hold — see kMaxPageStackBytes. Room is made
    // BEFORE the copy so the stack never stands above the budget.
    size_t held = completedPageBytes();
    while (!pages_.empty() &&
           (pages_.size() >= kMaxPages ||
            held + sheet.pix.size() > kMaxPageStackBytes)) {
        held -= pages_.front().pix.size();
        pages_.erase(pages_.begin());
        ++droppedPages_;
    }
    pages_.push_back(sheet);
    // Monotonic (unlike pages_.size(), held at 32 by the cap): the archiver
    // and the catch-up drain count on it.
    ++sheetsEjected_;
    std::fill(sheet.pix.begin(), sheet.pix.end(), uint8_t{0});
}

size_t ImageWriter::completedPageBytes() const
{
    size_t bytes = 0;
    for (const Page& p : pages_) bytes += p.pix.size();
    return bytes;
}

bool ImageWriter::currentPageBlank() const
{
    for (uint8_t v : current_.pix)
        if (v != 0) return false;
    return true;
}

bool ImageWriter::platenBlank() const
{
    if (!currentPageBlank()) return false;
    if (havePrev_)
        for (uint8_t v : prev_.pix)
            if (v != 0) return false;
    return true;
}

void ImageWriter::syncPaper(bool finalize)
{
    const double sh = defaultPageHeight_;
    const bool fanfold = paperKind_ == PaperKind::Fanfold;
    // A line that straddles a perforation lands on both sheets (fillDots
    // splits it), so fanfold paper moves on as soon as the line under the
    // head reaches past the bottom edge. A cut sheet does not: what hangs
    // past its edge is printed on nothing.
    const double reach = (fanfold && !finalize) ? kLineReachIn : 0.0;
    auto past = [&] {
        const double head = formTopAbs_ + curY_;
        const double bottom = sheetTopAbs_ + sh;
        return head >= bottom - 1e-9 || head + reach > bottom + 1e-9;
    };
    while (past()) {
        const double nextTop = sheetTopAbs_ + sh;
        const bool endOfPaper = paperEndAbs_ >= 0.0 && nextTop >= paperEndAbs_ - 1e-9;
        if (havePrev_) { retireSheet(prev_); havePrev_ = false; }
        if (!noPaper_) {
            if (finalize || endOfPaper || !fanfold) {
                retireSheet(current_);
            } else {
                std::swap(prev_, current_);   // still attached above the head
                havePrev_ = true;
                if (current_.pix.size() != prev_.pix.size()) {
                    current_.w = prev_.w; current_.h = prev_.h; current_.dpi = prev_.dpi;
                    current_.pix.assign(prev_.pix.size(), 0);
                } else {
                    std::fill(current_.pix.begin(), current_.pix.end(), uint8_t{0});
                }
            }
        }
        if (endOfPaper) noPaper_ = true;      // the platen: ink goes nowhere
        sheetTopAbs_ = nextTop;
        sheetInked_ = false;
        continuingSheet_ = false;
        ++revision_;
    }
    // The sheet above goes to the tray once the head is well onto this one.
    if (havePrev_ && formTopAbs_ + curY_ > sheetTopAbs_ + kAttachedIn) {
        retireSheet(prev_);
        havePrev_ = false;
    }
    // The paper-out sensor sees the trailing edge coming ([B] TR p. 74):
    // the Error light, and the printer deselects itself. What is still in
    // its buffer waits (advance() stops) — "you can resume printing without
    // losing any text" ([B] Owner's Manual p. 42).
    if (paperSensor_ && paperEndAbs_ >= 0.0 && !paperOut_ &&
        formTopAbs_ + curY_ >= paperEndAbs_ - kPaperOutWarnIn - 1e-9) {
        paperOut_ = true;
        online_ = false;
        if (trace_) traceEvent("PAPER OUT: the Error light, the printer deselected");
    }
    // The one line SELECT allows with the paper out has been fed: deselected
    // again.
    if (paperGrace_) { paperGrace_ = false; online_ = false; }
    // Backward: no further than the oldest sheet still attached.
    const double top = havePrev_ ? sheetTopAbs_ - sh : sheetTopAbs_;
    if (formTopAbs_ + curY_ < top - 1e-9) curY_ = top - formTopAbs_;
}

void ImageWriter::normaliseForm()
{
    // `curY_` back inside [0, form length) by moving the TOF along the strip
    // — the head itself does not move.
    const double len = pageHeightIn_;
    if (len <= 0.0) return;
    // Within a billionth of an inch is ON the boundary: 66 line feeds of
    // 1/6 inch must land exactly on the next form, not a hair above it.
    if (curY_ >= len - 1e-9 || curY_ < -1e-9) {
        const double k = std::floor((curY_ + 1e-9) / len);
        formTopAbs_ += k * len;
        curY_ -= k * len;
    }
    if (std::fabs(curY_) < 1e-9) curY_ = 0.0;
}

void ImageWriter::newPage(bool /*save*/, bool resetx)
{
    // To the next top of form ([B] TR p. 69, CTRL-L "Feeds paper to the next
    // TOF"): the paper moves on, crossing what perforations it crosses. A
    // sheet it leaves is finished (the tray, the history) — the guest asked
    // for paper motion, so a blank one goes too, as on the real desk.
    normaliseForm();
    formTopAbs_ += pageHeightIn_;
    curY_ = topMargin_;
    if (resetx) curX_ = leftMargin_;
    if (trace_) traceEvent("FORM next top of form at %.2f\" on the paper", formTopAbs_);
    syncPaper(/*finalize=*/true);
}

void ImageWriter::setTopOfForm()
{
    // ESC v — "Sets TOF to current position" ([B] TR Table 5-9 p. 69).
    formTopAbs_ += curY_;
    curY_ = 0.0;
}

void ImageWriter::lineFeed()
{
    if (sound_) sound_->paperFeed(lineSpacing_);
    if (modelProfile().lineage != IwLineage::CItoh) {
        // The other heads keep their own page model (their parsers set it):
        // a line that would not fit goes to the next form.
        curY_ += lineSpacing_;
        if (curY_ < 0.0) curY_ = 0.0;
        if (curY_ > bottomMargin_ - lineSpacing_) newPage(true, false);
        else syncPaper(false);
        return;
    }
    const bool skip = topMargin_ > 0.0;          // updateSwitch: B-3 open and it fits
    curY_ += lineSpacing_;
    if (lineSpacing_ >= 0.0) {
        if (skip && curY_ > bottomMargin_ - lineSpacing_ + 1e-9) {
            // The perforation skip: past the last half inch to the next
            // form's top half inch (TR p. 25).
            formTopAbs_ += pageHeightIn_;
            curY_ = topMargin_;
        } else {
            normaliseForm();                     // no skip: across the perforation
            if (skip && curY_ < topMargin_) curY_ = topMargin_;
        }
    } else {
        normaliseForm();                         // reverse: into the form above
    }
    syncPaper(false);
}

void ImageWriter::formFeed()
{
    // HOST convenience, not on the printer (the panel's "Tear off", a power
    // cycle from the host, quit, tests): the sheets on the platen go to the
    // tray — a blank one is not kept — and fresh paper comes up with its top
    // edge at the head, which is the new top of form.
    if (havePrev_) {
        const bool blank = std::all_of(prev_.pix.begin(), prev_.pix.end(),
                                       [](uint8_t v) { return v == 0; });
        if (!blank) retireSheet(prev_);
        havePrev_ = false;
    }
    if (!noPaper_ && !currentPageBlank()) retireSheet(current_);
    std::fill(current_.pix.begin(), current_.pix.end(), uint8_t{0});
    sheetTopAbs_ = std::max(sheetTopAbs_ + defaultPageHeight_, formTopAbs_ + curY_);
    formTopAbs_ = sheetTopAbs_;
    curY_ = topMargin_;
    curX_ = leftMargin_;
    // A cut sheet is replaced by the next one; a finite fanfold stack goes
    // on with what is left of it, and its end is the end.
    if (paperKind_ == PaperKind::CutSheet) {
        noPaper_ = false;
        restartStack();
    } else {
        noPaper_ = paperEndAbs_ >= 0.0 && sheetTopAbs_ >= paperEndAbs_ - 1e-9;
        if (noPaper_ && paperSensor_ && !paperOut_) { paperOut_ = true; online_ = false; }
    }
    continuingSheet_ = false;
    sheetInked_ = false;
    ++revision_;
}

void ImageWriter::ejectRenderedPage()
{
    // The LaserWriter's PostScript page: a whole sheet, even a blank one.
    if (!noPaper_) retireSheet(current_);
    formFeed();
}

bool ImageWriter::pressFormFeed()
{
    // The front panel's FORM FEED: "Only the On/Off button works when the
    // Select light is on. To do things like select Print Quality or issue a
    // Form Feed, you must press the Select button to turn off the Select
    // light" ([B] Owner's Manual p. 42). It feeds to the next TOF, like the
    // guest's CTRL-L ([B] TR p. 69: "The form feed (FF) command has the
    // same effect as pressing the Form Feed button").
    if (selected() || !powered_ || paperOut_) return false;
    newPage(true, true);
    return true;
}

// ── The kind of paper and how much of it ─────────────────────────────────

void ImageWriter::restartStack()
{
    // Where the paper ends: one sheet for a cut sheet, the stack for a
    // finite fanfold, nowhere for an endless one (the default, as before).
    if (paperKind_ == PaperKind::CutSheet)
        paperEndAbs_ = sheetTopAbs_ + defaultPageHeight_;
    else if (stackSheets_ > 0)
        paperEndAbs_ = sheetTopAbs_ + stackSheets_ * defaultPageHeight_;
    else
        paperEndAbs_ = -1.0;
    paperOut_ = false;
    paperGrace_ = false;
}

void ImageWriter::setPaperKind(PaperKind k, int stackSheets)
{
    if (k >= PaperKind::Count) k = PaperKind::Fanfold;
    stackSheets = std::clamp(stackSheets, 0, 9999);
    if (k == paperKind_ && stackSheets == stackSheets_) return;
    paperKind_ = k;
    stackSheets_ = stackSheets;
    formFeed();                           // what was printed goes to the tray…
    noPaper_ = false;                     // …and the new paper is in
    restartStack();
}

void ImageWriter::loadPaper()
{
    // The user puts paper in: a sheet, or a new fanfold stack, its top edge
    // at the print line (the TOF there). [F] Where a hand-loaded sheet's top
    // sits relative to the print head. Settled by: loading a cut sheet on a
    // real ImageWriter II and measuring its first line.
    // The Select light stays out until SELECT is pressed (Owner's Manual
    // p. 42): paper out had turned `online_` off, and nothing here turns it
    // back on.
    formFeed();
    noPaper_ = false;
    restartStack();
}

ImageWriter::PaperView ImageWriter::paperView() const
{
    PaperView v;
    v.sheetH = defaultPageHeight_;
    v.headY = formTopAbs_ + curY_ - sheetTopAbs_;
    v.formTop = formTopAbs_ - sheetTopAbs_;
    v.formLength = pageHeightIn_;
    v.hasPrevious = havePrev_;
    v.noPaper = noPaper_;
    return v;
}

// ── Dots on the paper ────────────────────────────────────────────────────

void ImageWriter::fillDots(double xInch, double yInch,
                           double wInch, double hInch)
{
    if (current_.pix.empty()) return;
    if (!lineInked_) noteLineInk();      // CAN's copy of the band, before the first dot
    if (noPaper_) return;                // past the end of the paper: the platen
    // Form-relative to the sheet under the head; a dot above its top edge is
    // on the sheet still attached above (a reverse feed).
    const double ys = formTopAbs_ + yInch - sheetTopAbs_;
    auto paint = [&](Page& pg, double y0in, double y1in) {
        int x0 = static_cast<int>(std::floor(xInch * dpi_ + 0.5));
        int x1 = static_cast<int>(std::floor((xInch + wInch) * dpi_ + 0.5));
        int y0 = static_cast<int>(std::floor(y0in * dpi_ + 0.5));
        int y1 = static_cast<int>(std::floor(y1in * dpi_ + 0.5));
        if (x1 <= x0) x1 = x0 + 1;       // a dot is never sub-pixel
        if (y1 <= y0) y1 = y0 + 1;
        x0 = std::max(x0, 0); y0 = std::max(y0, 0);
        x1 = std::min(x1, pg.w); y1 = std::min(y1, pg.h);
        if (x0 >= x1 || y0 >= y1) return;
        const uint8_t ink = static_cast<uint8_t>(color_ | 0x1F);
        for (int y = y0; y < y1; ++y) {
            uint8_t* row = pg.pix.data() + static_cast<size_t>(y) * pg.w;
            for (int x = x0; x < x1; ++x) row[x] |= ink;
        }
    };
    if (ys < 0.0 && havePrev_) paint(prev_, ys + defaultPageHeight_, ys + hInch + defaultPageHeight_);
    if (ys + hInch > 0.0) paint(current_, ys, ys + hInch);
    ++revision_;
}

} // namespace pom2
