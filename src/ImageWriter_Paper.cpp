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
// [B] ImageWriter II Technical Reference (Apple, 1986), read on the OCR and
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
#include <cstdint>
#include <cstdio>
#include <cstring>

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
// [B] Owner's Manual p. 44: Paper Load sets a single sheet's top of form
// 1/6 inch below its top edge (see formFeed).
constexpr double kPaperLoadTofIn = 1.0 / 6.0;
}

// ── Sheets ───────────────────────────────────────────────────────────────

void ImageWriter::retireSheet(Page& sheet)
{
    if (trace_) {
        traceFlushRow();
        std::fprintf(trace_, "[%8.3f] PAGE sheet to the tray (head at %.2f\" x %.2f\", "
                     "%zu on the stack)\n", traceClock_, curX_, curY_, pages_.size());
    }
    // Two ceilings, one rule (counted): the sheet count, and the bytes those
    // sheets hold — see kMaxPageStackBytes. Room is made BEFORE the copy so
    // the stack never stands above the budget. The oldest BLANK sheet goes
    // first, then the oldest: one form feed can cross 70 perforations (ESC H
    // 9999 on one-inch paper), and oldest-first pushed the one printed sheet
    // before them off the stack inside that unit, before the history saw it
    // (bug hunt 2026-12-09).
    sheet.serial = sheetsEjected_;
    sheet.blank = sheet.pix.empty() ||
                  std::all_of(sheet.pix.begin(), sheet.pix.end(),
                              [&](uint8_t b) { return b == sheet.pix.front(); });
    size_t held = completedPageBytes();
    while (!pages_.empty() &&
           (pages_.size() >= kMaxPages ||
            held + sheet.pix.size() > kMaxPageStackBytes)) {
        auto victim = std::find_if(pages_.begin(), pages_.end(),
                                   [](const Page& p) { return p.blank; });
        if (victim == pages_.end()) victim = pages_.begin();
        held -= victim->pix.size();
        pages_.erase(victim);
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
    if (lineSpacing_ == 0.0 && modelProfile().lineage == IwLineage::CItoh) return;
    if (sound_) sound_->paperFeed(lineSpacing_);
    if (modelProfile().lineage != IwLineage::CItoh) {
        // The Diablo 630 sends a line that would not fit to the next form; an
        // Epson does so only with its skip on (ESC N). [B] FX Series vol. 1 p. 111
        // (page image): switch 2-3 off "turns the skip-over-perforation feature OFF".
        curY_ += lineSpacing_;                   // below 0: above the TOF, ESC j
        const bool escp = modelProfile().lineage == IwLineage::EscP;
        const bool skip = !escp || bottomMargin_ < pageHeightIn_ - 1e-9;
        if (skip && curY_ > bottomMargin_ - lineSpacing_ + 1e-9) newPage(true, false);
        else { if (escp && curY_ >= 0.0) normaliseForm(); syncPaper(false); }
        return;
    }
    const bool skip = topMargin_ > 0.0;          // updateSwitch: B-3 open and it fits
    curY_ += lineSpacing_;
    if (lineSpacing_ >= 0.0) {
        // The perforation skip: past the last half inch of a form to the
        // next form's top half inch (TR p. 25). Tested on the head's place
        // IN its form — after a shorter ESC H the head can stand several
        // forms down, and skipping one form from there ran the paper BACK
        // (bug hunt 2026-12-09) — and the top half inch is skipped only when
        // the feed crossed into a new form: after ESC v or a power-on the
        // head is inside the top half inch on purpose, and its first line
        // feed is one line, not half an inch.
        const double formBefore = formTopAbs_;
        // Past a loaded format's bottom-of-form line (ImageWriter_CItoh.cpp).
        const bool pastBof = vfuSkipIn_ > 0.0 && curY_ < pageHeightIn_ - 1e-9 &&
                             curY_ > pageHeightIn_ - vfuSkipIn_ - 1e-9;
        if (pastBof || (skip && curY_ > bottomMargin_ - lineSpacing_ + 1e-9 && curY_ < pageHeightIn_ - 1e-9)) {
            formTopAbs_ += pageHeightIn_;
            curY_ = topMargin_;
        } else {
            normaliseForm();                     // across the perforation, forward only
            if (skip && formTopAbs_ != formBefore && curY_ < topMargin_) {
                curY_ = topMargin_;
            } else if (skip && curY_ > bottomMargin_ - lineSpacing_ + 1e-9) {
                formTopAbs_ += pageHeightIn_;
                curY_ = topMargin_;
            }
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
    // edge at the head, which is the new top of form (an ImageWriter II's
    // cut sheet: 1/6 inch below that edge, below).
    if (havePrev_) {
        const bool blank = std::all_of(prev_.pix.begin(), prev_.pix.end(),
                                       [](uint8_t v) { return v == 0; });
        if (!blank) retireSheet(prev_);
        havePrev_ = false;
    }
    const bool blank = noPaper_ || currentPageBlank();
    if (!blank) retireSheet(current_);
    std::fill(current_.pix.begin(), current_.pix.end(), uint8_t{0});
    // A sheet torn off moves the paper a whole sheet on; a BLANK platen
    // keeps its sheet (only the paper fed under the head is used up) — or
    // every host reset (Reset printer, a resolution or model change, the
    // launch's restore) took a blank sheet off a finite stack, and a
    // one-sheet stack came up out of paper (bug hunt 2026-12-09).
    sheetTopAbs_ = blank ? std::max(sheetTopAbs_, formTopAbs_ + curY_)
                         : std::max(sheetTopAbs_ + defaultPageHeight_, formTopAbs_ + curY_);
    formTopAbs_ = sheetTopAbs_;
    curY_ = topMargin_;
    curX_ = leftMargin_;
    // A cut sheet is replaced by the next one; a finite fanfold stack goes
    // on with what is left of it, and its end is the end.
    if (paperKind_ == PaperKind::CutSheet) {
        noPaper_ = false;
        restartStack();
        // [B] ImageWriter II Owner's Manual (Apple, 1985) p. 44, "Paper
        // Load": "pressing the Form Feed button causes the printer to load
        // the sheet with its top of form set 1/6 inch below the top edge of
        // the paper. In this position, printing begins on the first line of
        // the page" (page image); the glossary p. 115 says the same (OCR).
        // A single sheet only goes in that way, so every new cut sheet comes
        // up so. The ImageWriter II's feature: the other heads keep the
        // sheet's edge at the head. Fanfold keeps it too — its top of form
        // is where the user wound the paper at power-on (p. 44). [F] Where
        // the dot cell sits against that "print line". Settled by: a
        // hand-loaded sheet on a real ImageWriter II, its first line measured.
        if (model_ == IwModel::ImageWriterII) formTopAbs_ = sheetTopAbs_ + kPaperLoadTofIn;
    } else {
        noPaper_ = paperEndAbs_ >= 0.0 && sheetTopAbs_ >= paperEndAbs_ - 1e-9;
        if (noPaper_ && paperSensor_ && !paperOut_) { paperOut_ = true; online_ = false; }
    }
    continuingSheet_ = false;
    sheetInked_ = false;
    ++revision_;
    beginLine();   // a CTRL-X must not wind the paper back (cancelLine)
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
    beginLine();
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
    // The tear-off measures the paper against the OLD end (a cut sheet's
    // one sheet): its paper-out is not this paper's, and it must not leave
    // the printer deselected (bug hunt 2026-12-09).
    const bool wasOut = paperOut_, wasOnline = online_;
    formFeed();                           // what was printed goes to the tray…
    noPaper_ = false;                     // …and the new paper is in
    restartStack();
    if (!wasOut) online_ = wasOnline;
}

void ImageWriter::printHeldBuffer(const std::function<void()>& archive)
{
    // A few sheets at a time, taken before the stack's bound drops one.
    const auto drain = [&] {
        do {
            flushPending(true);
            if (archive) archive();
        } while (busy() && powered_ && !bufferHolds() && !dipError());
    };
    drain();
    // Each turn prints a line at least; the bound is for a job that only
    // ejects paper.
    for (int refill = 0; busy() && powered_ && refill < 256; ++refill) {
        selectWithPaper();
        drain();
    }
}

void ImageWriter::selectWithPaper()
{
    if (!powered_) return;
    if (paperOut_) loadPaper();
    setOnline(true);
}

void ImageWriter::loadPaper()
{
    // The user puts paper in: a new fanfold stack, its top edge at the print
    // line (the TOF there), or a sheet through Paper Load, its top of form
    // 1/6 inch below its top edge on the ImageWriter II ([B] Owner's Manual
    // p. 44; formFeed below sets it).
    // The Select light stays out until SELECT is pressed (Owner's Manual
    // p. 42): paper out had turned `online_` off, and nothing here turns it
    // back on. Only a REAL paper-out does that: the tear-off below, measured
    // against the old end, must not deselect a printer that had paper.
    const bool wasOut = paperOut_, wasOnline = online_;
    formFeed();
    noPaper_ = false;
    restartStack();
    if (!wasOut) online_ = wasOnline;
}

ImageWriter::PaperView ImageWriter::paperView() const
{
    PaperView v;
    v.sheetH = defaultPageHeight_;
    v.headY = formTopAbs_ + curY_ - sheetTopAbs_;
    v.formTop = formTopAbs_ - sheetTopAbs_;
    v.formLength = pageHeightIn_;
    v.noPaper = noPaper_;
    return v;
}

// ── Dots on the paper ────────────────────────────────────────────────────

double ImageWriter::wireDiameterIn() const
{
    // [B] Apple, Technical Procedures ImageWriter II, "Basics" 13 (rev. May
    // 91, archive.org Apple_Technical_Procedures_ImageWriter_II, page image):
    // "Head Dot Diameter — ImageWriter: Wire diameter is .35 mm. ImageWriter
    // II: Wire diameter is .30 mm." 0.30 mm is 0.85 of the 1/72-in row pitch,
    // 1.42 of the 1/120-in draft column. [A] A 300 dpi scan of real 144 x 144
    // graphics (github.com/gamache/imagewriter @ b92ec168,
    // images/lenna-quality-1.png, measured 2026-12-09) gives isolated dots of
    // about 0.65 of the pitch at half depth: a scan's blur and the light
    // strikes of single dots both shrink that figure, so the wire is used.
    // The other heads have no source for their wire: square dots.
    switch (model_) {
    case IwModel::ImageWriterII: return 0.30 / 25.4;
    case IwModel::ImageWriterI:  return 0.35 / 25.4;
    default:                     return 0.0;
    }
}

void ImageWriter::ensureDotStamp(double dpx)
{
    // One strike — the common case, every dot of a glyph or a graphics
    // column — stamps a precomputed dot: the same ink as inkBox's `round`,
    // measured at the dot centre's sub-pixel phase (1/8 px), without a square
    // root per pixel.
    if (dpx == dotStampKey_) return;
    dotStampKey_ = dpx;
    const double r = 0.5 * dpx;
    dotStampR_ = static_cast<int>(std::ceil(r + 0.5));
    const int n = 2 * dotStampR_ + 1;
    dotStamp_.assign(static_cast<size_t>(64) * n * n, 0);
    dotStampBox_.assign(static_cast<size_t>(64) * 4, 0);
    for (int fy = 0; fy < 8; ++fy)
        for (int fx = 0; fx < 8; ++fx) {
            uint8_t* st = dotStamp_.data() + static_cast<size_t>(fy * 8 + fx) * n * n;
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i) {
                    // pixel (base + i - R) centre vs the dot at base + f
                    const double dx = (i - dotStampR_ + 0.5) - fx / 8.0;
                    const double dy = (j - dotStampR_ + 0.5) - fy / 8.0;
                    const double cov = r + 0.5 - std::sqrt(dx * dx + dy * dy);
                    st[j * n + i] = cov <= 0.0 ? 0
                        : static_cast<uint8_t>((cov >= 1.0 ? 1.0 : cov) * 31.0 + 0.5);
                }
            // Only the inked part is visited.
            int i0 = n, i1 = -1, j0 = n, j1 = -1;
            for (int j = 0; j < n; ++j)
                for (int i = 0; i < n; ++i)
                    if (st[j * n + i]) {
                        i0 = std::min(i0, i); i1 = std::max(i1, i);
                        j0 = std::min(j0, j); j1 = std::max(j1, j);
                    }
            uint8_t* box = dotStampBox_.data() + (fy * 8 + fx) * 4;
            box[0] = static_cast<uint8_t>(i0); box[1] = static_cast<uint8_t>(i1 + 1);
            box[2] = static_cast<uint8_t>(j0); box[3] = static_cast<uint8_t>(j1 + 1);
        }
    // The word form: lane i of row j is stamp pixel i, in memory order (built
    // through memcpy, so it holds on either byte order — the arithmetic in
    // inkBox never carries from one lane to the next). 2R+1 <= 8 for every
    // wire at every density up to kMaxDpi (0.35 mm at 300 dpi: 7).
    dotStampWord_.assign(static_cast<size_t>(64) * 8, 0);
    dotStampMask_.assign(static_cast<size_t>(64) * 8, 0);
    if (n <= 8) {
        for (int ph = 0; ph < 64; ++ph)
            for (int j = 0; j < n; ++j) {
                uint8_t ink[8] = {}, lane[8] = {};
                for (int i = 0; i < n; ++i) {
                    ink[i]  = dotStamp_[static_cast<size_t>(ph) * n * n + j * n + i];
                    lane[i] = ink[i] ? 0xFF : 0x00;
                }
                std::memcpy(&dotStampWord_[static_cast<size_t>(ph) * 8 + j], ink, 8);
                std::memcpy(&dotStampMask_[static_cast<size_t>(ph) * 8 + j], lane, 8);
            }
    }
}

namespace {

// Eight pixels at once, each as a round dot adds ink: low five bits + ink
// (<= 62, so no carry leaves a lane), a lane past 31 saturates to 31, the
// ribbon band ORs where the dot inks. A lane with no ink adds 0 and keeps its
// byte. Adding then saturating is min(31, a + b), so a pass added at once
// and the same dots added one by one leave the same page.
inline uint64_t addInk(uint64_t v, uint64_t ink, uint64_t lane, uint64_t bandAll)
{
    constexpr uint64_t kLo  = 0x1F1F1F1F1F1F1F1FULL;
    constexpr uint64_t kHi  = 0xE0E0E0E0E0E0E0E0ULL;
    constexpr uint64_t kOvf = 0x2020202020202020ULL;
    const uint64_t sum = (v & kLo) + ink;
    const uint64_t ovf = sum & kOvf;
    const uint64_t lo  = (sum | (ovf - (ovf >> 5))) & kLo;
    return (v & kHi) | (bandAll & lane) | lo;
}

} // namespace

void ImageWriter::inkBox(Page& pg, double xInch, double y0in, double wInch, double hInch,
                         double cellW, double cellH, double wire, uint8_t color)
{
    // Square: the whole box, full ink, the colour bands OR'd — POM2's look
    // until 2026-12-09 and the heads with no wire diameter.
    if (wire <= 0.0) {
        int x0 = static_cast<int>(std::floor(xInch * dpi_ + 0.5));
        int x1 = static_cast<int>(std::floor((xInch + wInch) * dpi_ + 0.5));
        int y0 = static_cast<int>(std::floor(y0in * dpi_ + 0.5));
        int y1 = static_cast<int>(std::floor((y0in + hInch) * dpi_ + 0.5));
        if (x1 <= x0) x1 = x0 + 1;       // a dot is never sub-pixel
        if (y1 <= y0) y1 = y0 + 1;
        x0 = std::max(x0, 0); y0 = std::max(y0, 0);
        x1 = std::min(x1, pg.w); y1 = std::min(y1, pg.h);
        if (x0 >= x1 || y0 >= y1) return;
        const uint8_t ink = static_cast<uint8_t>(color | 0x1F);
        for (int y = y0; y < y1; ++y) {
            uint8_t* row = pg.pix.data() + static_cast<size_t>(y) * pg.w;
            for (int x = x0; x < x1; ++x) row[x] |= ink;
        }
        return;
    }
    const uint8_t band = static_cast<uint8_t>(color & 0xE0);
    const bool single = (cellW <= 0.0 || cellW >= wInch) && (cellH <= 0.0 || cellH >= hInch);

    if (single) {
        ensureDotStamp(wire * dpi_);
        const int R = dotStampR_, n = 2 * R + 1;
        const double cx = (xInch + 0.5 * wInch) * dpi_, cy = (y0in + 0.5 * hInch) * dpi_;
        int bx = static_cast<int>(std::floor(cx)), by = static_cast<int>(std::floor(cy));
        int fx = static_cast<int>((cx - bx) * 8.0 + 0.5), fy = static_cast<int>((cy - by) * 8.0 + 0.5);
        if (fx == 8) { fx = 0; ++bx; }
        if (fy == 8) { fy = 0; ++by; }
        const uint8_t* st = dotStamp_.data() + static_cast<size_t>(fy * 8 + fx) * n * n;
        const uint8_t* box = dotStampBox_.data() + (fy * 8 + fx) * 4;
        const int j0 = std::max<int>(box[2], R - by), j1 = std::min<int>(box[3], pg.h - by + R);
        if (n <= 8 && bx - R >= 0 && bx - R + 8 <= pg.w) {
            const uint64_t bandAll = 0x0101010101010101ULL * band;
            const size_t ph = static_cast<size_t>(fy * 8 + fx) * 8;
            for (int j = j0; j < j1; ++j) {
                uint8_t* row = pg.pix.data() + static_cast<size_t>(by - R + j) * pg.w + (bx - R);
                uint64_t v;
                std::memcpy(&v, row, 8);
                v = addInk(v, dotStampWord_[ph + j], dotStampMask_[ph + j], bandAll);
                std::memcpy(row, &v, 8);
            }
            return;
        }
        const int i0 = std::max<int>(box[0], R - bx), i1 = std::min<int>(box[1], pg.w - bx + R);
        for (int j = j0; j < j1; ++j) {
            uint8_t* row = pg.pix.data() + static_cast<size_t>(by - R + j) * pg.w + (bx - R);
            const uint8_t* srow = st + j * n;
            for (int i = i0; i < i1; ++i) {
                const int sum = (row[i] & 0x1F) + srow[i];
                row[i] = static_cast<uint8_t>((row[i] & 0xE0) | (srow[i] ? band : 0) |
                                              (sum > 31 ? 31 : sum));
            }
        }
        return;
    }

    // Round over a box: a pin of the wire's diameter at the centre of every
    // strike in it — the strike centres fill a rectangle (a segment for
    // bold's second pass or an underline), and the ink is every point within
    // a radius of it. Anti-aliased by the pixel centre's distance to that
    // edge (one pixel of ramp), at the page's resolution. Ink ADDS,
    // saturating: where two dots overlap the paper takes both strikes, and a
    // pixel two rows of dots each half cover is whole — which is what keeps
    // an area of overlapping dots solid. The colour bands are OR'd per pixel
    // as before, so an overprint mixes per dot.
    const double s  = static_cast<double>(dpi_);
    const double r  = 0.5 * wire * s;
    const double cw = (cellW > 0.0 && cellW < wInch) ? cellW : wInch;
    const double ch = (cellH > 0.0 && cellH < hInch) ? cellH : hInch;
    const double cx0 = (xInch + 0.5 * cw) * s, cx1 = (xInch + wInch - 0.5 * cw) * s;
    const double cy0 = (y0in + 0.5 * ch) * s,  cy1 = (y0in + hInch - 0.5 * ch) * s;
    const int x0 = std::max(0, static_cast<int>(std::floor(cx0 - r - 0.5)));
    const int x1 = std::min(pg.w, static_cast<int>(std::ceil(cx1 + r + 0.5)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy0 - r - 0.5)));
    const int y1 = std::min(pg.h, static_cast<int>(std::ceil(cy1 + r + 0.5)));
    for (int y = y0; y < y1; ++y) {
        const double py = y + 0.5;
        const double dy = std::max(0.0, std::max(cy0 - py, py - cy1));
        uint8_t* row = pg.pix.data() + static_cast<size_t>(y) * pg.w;
        for (int x = x0; x < x1; ++x) {
            const double px = x + 0.5;
            const double dx = std::max(0.0, std::max(cx0 - px, px - cx1));
            const double cov = r + 0.5 - std::sqrt(dx * dx + dy * dy);
            if (cov <= 0.0) continue;
            const int add = static_cast<int>((cov >= 1.0 ? 1.0 : cov) * 31.0 + 0.5);
            if (add == 0) continue;
            const int sum = std::min(31, (row[x] & 0x1F) + add);
            row[x] = static_cast<uint8_t>((row[x] & 0xE0) | band | sum);
        }
    }
}

void ImageWriter::fillDots(double xInch, double yInch, double wInch, double hInch,
                           double cellW, double cellH)
{
    if (current_.pix.empty()) return;
    if (!lineInked_) noteLineInk();      // CAN's copy of the band, before the first dot
    if (noPaper_) return;                // past the end of the paper: the platen
    // Form-relative to the sheet under the head; a dot above its top edge is
    // on the sheet still attached above (a reverse feed).
    const double ys = formTopAbs_ + yInch - sheetTopAbs_;
    const double wire = dotShape_ == DotShape::Round ? wireDiameterIn() : 0.0;
    if (ys - wire < 0.0 && havePrev_)
        inkBox(prev_, xInch, ys + defaultPageHeight_, wInch, hInch, cellW, cellH, wire, color_);
    if (ys + hInch > 0.0 || wire > 0.0)
        inkBox(current_, xInch, ys, wInch, hInch, cellW, cellH, wire, color_);
    ++revision_;
}

void ImageWriter::passOrigin(double xInch, double yInch, int& bx, int& by, int& phase) const
{
    // The origin's pixel and its 1/8-pixel phase, as inkBox places one dot;
    // every dot of a pass keeps its offset from it.
    const double ox = xInch * dpi_, oy = (formTopAbs_ + yInch - sheetTopAbs_) * dpi_;
    bx = static_cast<int>(std::floor(ox));
    by = static_cast<int>(std::floor(oy));
    int fx = static_cast<int>((ox - bx) * 8.0 + 0.5), fy = static_cast<int>((oy - by) * 8.0 + 0.5);
    if (fx == 8) { fx = 0; ++bx; }
    if (fy == 8) { fy = 0; ++by; }
    phase = fy * 8 + fx;
}

void ImageWriter::buildPass(InkPass& p, const PassDots& pass, int phase, double wire)
{
    // Strike the dots one by one exactly as fillDots would, on a scratch page
    // whose origin pixel sits at the same phase, and keep the inked part.
    const int fx = phase & 7, fy = phase >> 3;
    const double wirePx = wire * dpi_;
    p.words = p.rows = 0;
    p.ink.clear(); p.lane.clear();
    passXy_.clear();
    if (pass.emit) pass.emit(pass.ctx, passXy_);
    if (passXy_.empty()) return;
    double minX = passXy_[0], maxX = minX, minY = passXy_[1], maxY = minY;
    for (size_t i = 0; i < passXy_.size(); i += 2) {
        minX = std::min(minX, passXy_[i]);     maxX = std::max(maxX, passXy_[i]);
        minY = std::min(minY, passXy_[i + 1]); maxY = std::max(maxY, passXy_[i + 1]);
    }
    const int margin = static_cast<int>(std::ceil(wirePx)) + 3;
    const int offX = margin - static_cast<int>(std::floor(minX * dpi_));
    const int offY = margin - static_cast<int>(std::floor(minY * dpi_));
    passPage_.dpi = dpi_;
    passPage_.w = offX + static_cast<int>(std::ceil((maxX + pass.inkW) * dpi_)) + margin;
    passPage_.h = offY + static_cast<int>(std::ceil((maxY + pass.inkH) * dpi_)) + margin;
    passPage_.pix.assign(static_cast<size_t>(passPage_.w) * passPage_.h, 0);
    const double x0 = (offX + fx / 8.0) / dpi_, y0 = (offY + fy / 8.0) / dpi_;
    for (size_t i = 0; i < passXy_.size(); i += 2)
        inkBox(passPage_, x0 + passXy_[i], y0 + passXy_[i + 1],
               pass.inkW, pass.inkH, pass.cellW, pass.cellH, wire, 0);
    int i0 = passPage_.w, i1 = -1, j0 = passPage_.h, j1 = -1;
    for (int j = 0; j < passPage_.h; ++j)
        for (int i = 0; i < passPage_.w; ++i)
            if (passPage_.pix[static_cast<size_t>(j) * passPage_.w + i]) {
                i0 = std::min(i0, i); i1 = std::max(i1, i);
                j0 = std::min(j0, j); j1 = std::max(j1, j);
            }
    if (i1 < 0) return;
    p.ox = i0 - offX;
    p.oy = j0 - offY;
    p.words = (i1 - i0 + 8) / 8;
    p.rows = j1 - j0 + 1;
    p.ink.assign(static_cast<size_t>(p.words) * p.rows, 0);
    p.lane.assign(p.ink.size(), 0);
    for (int j = 0; j < p.rows; ++j)
        for (int w = 0; w < p.words; ++w) {
            uint8_t ink[8] = {}, lane[8] = {};
            for (int k = 0; k < 8; ++k) {
                const int i = i0 + w * 8 + k;
                if (i > i1) break;
                ink[k]  = passPage_.pix[static_cast<size_t>(j0 + j) * passPage_.w + i];
                lane[k] = ink[k] ? 0xFF : 0x00;
            }
            std::memcpy(&p.ink[static_cast<size_t>(j) * p.words + w], ink, 8);
            std::memcpy(&p.lane[static_cast<size_t>(j) * p.words + w], lane, 8);
        }
}

bool ImageWriter::layPass(const InkPass& p, int bx, int by)
{
    // Nothing struck: nothing happens, as with no fillDots at all.
    if (p.rows == 0) return true;
    // The pass must lie whole on the sheet under the head; at an edge, or
    // reaching the sheet above, the dots go one by one (fillDots clips them
    // and splits them across the perforation).
    const int x0 = bx + p.ox, y0 = by + p.oy;
    if (x0 < 0 || y0 < 0 || x0 + p.words * 8 > current_.w || y0 + p.rows > current_.h)
        return false;
    if (!lineInked_) noteLineInk();      // CAN's copy of the band, before the first dot
    if (noPaper_) return true;           // past the end of the paper: the platen
    const uint64_t bandAll = 0x0101010101010101ULL * static_cast<uint8_t>(color_ & 0xE0);
    uint8_t* row = current_.pix.data() + static_cast<size_t>(y0) * current_.w + x0;
    const size_t stride = static_cast<size_t>(current_.w);
    const uint64_t* ink = p.ink.data();
    const uint64_t* lane = p.lane.data();
    for (int j = 0; j < p.rows; ++j, row += stride)
        for (int w = 0; w < p.words; ++w, ++ink, ++lane) {
            uint64_t v;
            std::memcpy(&v, row + 8 * w, 8);
            v = addInk(v, *ink, *lane, bandAll);
            std::memcpy(row + 8 * w, &v, 8);
        }
    ++revision_;
    return true;
}

bool ImageWriter::strikePass(double xInch, double yInch, const PassDots& pass)
{
    if (!dotPasses_ || dotShape_ != DotShape::Round || current_.pix.empty()) return false;
    const double wire = wireDiameterIn();
    if (wire <= 0.0) return false;
    int bx = 0, by = 0, phase = 0;
    passOrigin(xInch, yInch, bx, by, phase);
    const double wirePx = wire * dpi_;
    const double geom[5] = {pass.geom, pass.inkW, pass.inkH, pass.cellW, pass.cellH};

    // FNV-style mix of the key; equal keys always land in the same slot.
    auto bitsOf = [](double d) { uint64_t u; std::memcpy(&u, &d, 8); return u; };
    uint64_t h = 1469598103934665603ULL;
    auto mix = [&h](uint64_t v) { h = (h ^ v) * 1099511628211ULL; h ^= h >> 29; };
    mix(pass.content[0]); mix(pass.content[1]);
    for (double g : geom) mix(bitsOf(g));
    mix(bitsOf(wirePx)); mix(static_cast<uint64_t>(phase));
    // Open addressing, eight probes: a pass is always met before the first
    // empty slot of its walk (nothing is removed, only replaced in place).
    // Full past three quarters, the table starts over.
    constexpr size_t kSlots = 4096;
    if (inkPasses_.empty() || inkPassCount_ > kSlots * 3 / 4) {
        inkPasses_.assign(kSlots, InkPass{});
        inkPassCount_ = 0;
    }
    InkPass* hit = nullptr;
    InkPass* slot = nullptr;
    for (size_t k = 0, i = h & (kSlots - 1); k < 8; ++k, i = (i + 1) & (kSlots - 1)) {
        InkPass& q = inkPasses_[i];
        if (q.phase < 0) { slot = &q; ++inkPassCount_; break; }
        if (q.phase == phase && q.wirePx == wirePx &&
            q.content[0] == pass.content[0] && q.content[1] == pass.content[1] &&
            std::memcmp(q.geom, geom, sizeof geom) == 0) { hit = &q; break; }
    }
    if (!hit) {
        InkPass& p = slot ? *slot : inkPasses_[h & (kSlots - 1)];
        p.content[0] = pass.content[0]; p.content[1] = pass.content[1];
        std::memcpy(p.geom, geom, sizeof geom);
        p.wirePx = wirePx;
        p.phase = phase;
        buildPass(p, pass, phase, wire);
        hit = &p;
    }
    const InkPass& p = *hit;
    return layPass(p, bx, by);
}

const ImageWriter::ColumnInk& ImageWriter::columnNibble(int phase, unsigned bits, double wire)
{
    ColumnInk& c = columnNibbles_[static_cast<size_t>(phase) * 16 + bits];
    if (c.at >= 0) return c;
    struct Nibble { unsigned bits; double dotH; };
    const Nibble nb{bits, columnGeom_[2]};
    PassDots pass;
    pass.inkW = columnGeom_[0]; pass.inkH = columnGeom_[2];
    pass.cellW = columnGeom_[1]; pass.cellH = columnGeom_[2];
    pass.ctx = &nb;
    pass.emit = [](const void* ctx, std::vector<double>& xy) {
        const Nibble& q = *static_cast<const Nibble*>(ctx);
        for (int t = 0; t < 4; ++t)
            if (q.bits & (1u << t)) { xy.push_back(0.0); xy.push_back(t * q.dotH); }
    };
    InkPass tmp;
    buildPass(tmp, pass, phase, wire);
    c.at = static_cast<int32_t>(columnPool_.size());
    c.ox = static_cast<int16_t>(tmp.ox);
    c.oy = static_cast<int16_t>(tmp.oy);
    c.words = static_cast<uint8_t>(tmp.words);
    c.rows = static_cast<uint8_t>(tmp.rows);
    for (size_t k = 0; k < tmp.ink.size(); ++k) {
        columnPool_.push_back(tmp.ink[k]);
        columnPool_.push_back(tmp.lane[k]);
    }
    return c;
}

const ImageWriter::ColumnInk& ImageWriter::columnByte(int phase, unsigned byte, double wire)
{
    // The two halves added: the top four dots at the byte's phase, the bottom
    // four columnHalf8_ eighths of a pixel lower (the phase they would have
    // had alone, give or take the eighth both are rounded to).
    if (columnBytes_[static_cast<size_t>(phase) * 256 + byte].at >= 0)
        return columnBytes_[static_cast<size_t>(phase) * 256 + byte];
    const int fx = phase & 7, fy = phase >> 3;
    const int y2 = fy + columnHalf8_;
    const int dy = y2 >> 3;                       // columnHalf8_ >= 0
    const int phase2 = (y2 & 7) * 8 + fx;
    const ColumnInk lo = columnNibble(phase, byte & 15, wire);
    const ColumnInk hi = columnNibble(phase2, byte >> 4, wire);
    ColumnInk& c = columnBytes_[static_cast<size_t>(phase) * 256 + byte];
    c.at = static_cast<int32_t>(columnPool_.size());
    if (lo.rows && hi.rows && (lo.ox != hi.ox || lo.words != hi.words)) {
        c.split = true;                           // laid half by half
        return c;
    }
    const ColumnInk& any = lo.rows ? lo : hi;
    const int top = lo.rows ? (hi.rows ? std::min<int>(lo.oy, dy + hi.oy) : lo.oy) : dy + hi.oy;
    const int bot = std::max(lo.rows ? lo.oy + lo.rows : top, hi.rows ? dy + hi.oy + hi.rows : top);
    if (bot - top > 255) { c.split = true; return c; }
    c.ox = any.ox;
    c.oy = static_cast<int16_t>(top);
    c.words = any.words;
    c.rows = static_cast<uint8_t>(bot - top);
    columnPool_.resize(columnPool_.size() + static_cast<size_t>(c.rows) * c.words * 2, 0);
    auto add = [&](const ColumnInk& h, int off) {
        if (!h.rows) return;
        for (int j = 0; j < h.rows; ++j)
            for (int w = 0; w < h.words; ++w) {
                const size_t src = static_cast<size_t>(h.at) + (static_cast<size_t>(j) * h.words + w) * 2;
                const size_t dst = static_cast<size_t>(c.at) +
                                   (static_cast<size_t>(off + j) * c.words + w) * 2;
                columnPool_[dst] = addInk(columnPool_[dst], columnPool_[src], 0, 0);
                columnPool_[dst + 1] |= columnPool_[src + 1];
            }
    };
    add(lo, lo.oy - top);
    add(hi, dy + hi.oy - top);
    return c;
}

bool ImageWriter::layColumnInk(const ColumnInk& c, int bx, int by, uint64_t bandAll)
{
    if (c.rows == 0) return true;
    const int x0 = bx + c.ox, y0 = by + c.oy;
    if (x0 < 0 || y0 < 0 || x0 + c.words * 8 > current_.w || y0 + c.rows > current_.h)
        return false;
    uint8_t* row = current_.pix.data() + static_cast<size_t>(y0) * current_.w + x0;
    const size_t stride = static_cast<size_t>(current_.w);
    const uint64_t* src = columnPool_.data() + c.at;
    if (c.words == 1) {                  // a column: one word a row
        for (int j = 0; j < c.rows; ++j, row += stride, src += 2) {
            uint64_t v;
            std::memcpy(&v, row, 8);
            v = addInk(v, src[0], src[1], bandAll);
            std::memcpy(row, &v, 8);
        }
        return true;
    }
    for (int j = 0; j < c.rows; ++j, row += stride)
        for (int w = 0; w < c.words; ++w, src += 2) {
            uint64_t v;
            std::memcpy(&v, row + 8 * w, 8);
            v = addInk(v, src[0], src[1], bandAll);
            std::memcpy(row + 8 * w, &v, 8);
        }
    return true;
}

unsigned ImageWriter::strikeColumn(double xInch, double yInch, const uint8_t* column,
                                   int bytes, bool msbTop, double inkW, double dotW, double dotH,
                                   double wire)
{
    // Graphics come a column at a time, tens of thousands a page: each byte's
    // pattern and phase index a table straight, with no key to hash. A byte
    // is made by adding its two halves, sixteen patterns of four pins (made
    // from the dots), so the first page is not spent making 256 x phases
    // passes from scratch. Ink adds, so what is laid is what the dots leave
    // one by one. The tables hold one geometry (the run's densities, the
    // wire, the page's resolution) and start over when it changes.
    unsigned left = 0;
    for (int i = 0; i < bytes; ++i) if (column[i]) left |= 1u << i;
    if (!left || !dotPasses_ || wire <= 0.0 || current_.pix.empty()) return left;
    const double geom[5] = {inkW, dotW, dotH, wire, static_cast<double>(dpi_)};
    if (columnNibbles_.empty() || std::memcmp(columnGeom_, geom, sizeof geom) != 0) {
        std::memcpy(columnGeom_, geom, sizeof geom);
        columnNibbles_.assign(64 * 16, ColumnInk{});
        columnBytes_.assign(64 * 256, ColumnInk{});
        columnPool_.clear();
        columnHalf8_ = static_cast<int>(std::floor(4.0 * dotH * dpi_ * 8.0 + 0.5));
    }
    // [the walk] C. Itoh packs pin 1 (top) in bit 0, Epson in bit 7: the
    // tables take the top dot in bit 0.
    static constexpr uint8_t kRev4[16] = {0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15};
    const double ox = xInch * dpi_;
    int bx = static_cast<int>(std::floor(ox));
    int fx = static_cast<int>((ox - bx) * 8.0 + 0.5);
    if (fx == 8) { fx = 0; ++bx; }
    const double ys = formTopAbs_ + yInch - sheetTopAbs_;
    const uint64_t bandAll = 0x0101010101010101ULL * static_cast<uint8_t>(color_ & 0xE0);
    bool inked = false, laid = false;
    for (int i = 0; i < bytes; ++i) {
        const uint8_t raw = column[i];
        if (!raw) continue;
        const unsigned b = msbTop ? static_cast<unsigned>(kRev4[raw >> 4] | kRev4[raw & 15] << 4) : raw;
        const double oy = (ys + i * 8 * dotH) * dpi_;
        int by = static_cast<int>(std::floor(oy));
        int fy = static_cast<int>((oy - by) * 8.0 + 0.5);
        if (fy == 8) { fy = 0; ++by; }
        const int phase = fy * 8 + fx;
        const ColumnInk& c0 = columnBytes_[static_cast<size_t>(phase) * 256 + b];
        const ColumnInk& c = c0.at >= 0 ? c0 : columnByte(phase, b, wire);
        // The first ink of the line: CAN's copy of the band, before it.
        auto firstInk = [&] {
            if (!inked && !lineInked_) noteLineInk();
            inked = true;
            return !noPaper_;
        };
        if (!c.split) {
            const int x0 = bx + c.ox, y0 = by + c.oy;
            if (x0 < 0 || y0 < 0 || x0 + c.words * 8 > current_.w || y0 + c.rows > current_.h)
                continue;                          // the edge: dot by dot
            if (firstInk()) laid = layColumnInk(c, bx, by, bandAll) || laid;
            left &= ~(1u << i);
            continue;
        }
        const ColumnInk& lo = columnNibble(phase, b & 15, wire);
        const int y2 = fy + columnHalf8_;
        const ColumnInk& hi = columnNibble((y2 & 7) * 8 + fx, b >> 4, wire);
        const int by2 = by + (y2 >> 3);
        auto fits = [&](const ColumnInk& h, int yb) {
            const int x0 = bx + h.ox, y0 = yb + h.oy;
            return h.rows == 0 || (x0 >= 0 && y0 >= 0 && x0 + h.words * 8 <= current_.w &&
                                   y0 + h.rows <= current_.h);
        };
        if (!fits(lo, by) || !fits(hi, by2)) continue;
        if (firstInk()) {
            layColumnInk(lo, bx, by, bandAll);
            layColumnInk(hi, bx, by2, bandAll);
            laid = true;
        }
        left &= ~(1u << i);
    }
    if (laid) ++revision_;
    return left;
}

} // namespace pom2
