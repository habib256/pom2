// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// ImageWriter_EscP — the Epson ESC/P head (FX-80, MX-80, RX-80): its byte
// grammar over the shared ImageWriter mechanism. Split out of ImageWriter.cpp
// (at its size budget) when the 2026-10-27 hunt brought the control codes,
// tab stops and parameterised commands up to the FX manuals.

#include "ImageWriter.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pom2 {

namespace {
constexpr uint8_t kSwitchACharsetMask = 0x07;   // A-1..A-3, ImageWriter::charsetIndex
}

// ═════════════════════════════════════════════════════════════════════════
// Epson FX-80 — ESC/P (printer plan phase C3)
// ═════════════════════════════════════════════════════════════════════════
//
// A second command grammar over the SAME mechanism: the page, the dot
// plotter, the ribbon, the pacing and the paper below this layer are the ones
// the C. Itoh heads use. Only the byte grammar differs — and it differs
// enough that sharing a dispatch is impossible (`ESC G` is graphics on one
// family and double-strike on the other).
//
// Reference: Epson FX-80 User's Manual, Appendix A (command summary),
// cross-checked against mikedaley/web-a2e's `src/js/printer/epson-fx80.js`.
//
// WHAT IS NOT IMPLEMENTED, deliberately and visibly: user-defined characters
// (ESC &, ESC %, ESC :), the vertical forms unit's other channels (ESC b,
// ESC /). CAN and DEL are dropped: they edit the
// printer's line buffer (FX Series vol. 2 p. 290), which this head has not.
// Each command is CONSUMED with its
// parameters where the length is knowable, so a stray parameter never prints
// as text — the failure mode that makes a partial ESC/P parser look like
// gibberish rather than like a missing feature.

namespace {
/// ESC * density modes → horizontal dots per inch. [B] Epson FX Series
/// User's Manual vol. 1 (1984) p. 151 Table 11-1 (page image): modes 0-6.
/// [B] Mode 7, 144 dpi: Epson ESC/P Reference Manual (December 1997) p. C-179
/// (text), 9-pin ESC *. Its Command Table, 9-pin printers 1983-1985 (text),
/// gives mode 7 to the FX-80+, FX-85 and FX-286, not to the FX-80 or RX-80.
/// Mode 5, 72 dpi: vol. 2 p. 290 (page image) says the FX's only, that table
/// lists it for the RX-80 too; POM2's RX-80 takes it (the screen dump).
int epsonStarDpi(uint8_t mode)
{
    switch (mode) {
    case 0: return 60;
    case 1: return 120;
    case 2: return 120;    // double-speed: same pitch, adjacent dots skipped
    case 3: return 240;
    case 4: return 80;
    case 5: return 72;
    case 6: return 90;
    case 7: return 144;
    default: return 60;
    }
}

/// Carriage speed of an FX graphics pass, inches a second: the same table's
/// "Head speed" column.
double fxGraphicsIps(uint8_t mode)
{
    return mode == 0 || mode == 2 ? 16.0 : mode == 5 ? 12.0 : 8.0;
}

/// Codes a head does not have, among those the parser acts on (the
/// kEscP* flags cover the rest). Their parameters are still consumed.
/// [B] Type II: MX-80 Type II Operation Manual pp. 56-57 (page images), the
/// whole list: ESC 0 2 8 9 A B C D E F K L N O Q R SO SI. The 1980 manual
/// (p. 101, page image) has ESC G, H and 1 as well but no graphics, so no one
/// printer had both.
/// [B] Graftrax-Plus: FX-80 User's Manual (1983) pp. 277-278 Table G-1 (page
/// images), column "MX GT+".
/// [B] The RX-80 and the FX-80: FX Series vol. 2 pp. 291 and 293 and ESC/P
/// Reference p. T-32 (page images): ESC j "On the FX-80 only", ESC f and e "On
/// the RX-80 only", ESC B and b "On the FX and RX-100 only"; for ESC D, "For
/// the RX-80, see ESCape 'e'".
bool headLacks(IwModel m, uint8_t cmd)
{
    const char* lacks = m == IwModel::EpsonMX80         ? "@GHW-1J3MPYZjlef?"
                      : m == IwModel::EpsonMX80Graftrax ? "MPRYZBbjlef?\x0E\x0F"
                      : m == IwModel::EpsonRX80         ? "BDbj"
                      : m == IwModel::EpsonFX80         ? "ef" : "";
    return cmd != 0 && std::strchr(lacks, cmd) != nullptr;
}

/// ESC K / L / Y / Z → 0-3, their power-on densities; -1 for another letter.
int epsonGfxLetter(uint8_t c)
{
    return c == 'K' ? 0 : c == 'L' ? 1 : c == 'Y' ? 2 : c == 'Z' ? 3 : -1;
}

bool isMx(IwModel m)
{
    return m == IwModel::EpsonMX80 || m == IwModel::EpsonMX80Graftrax;
}
} // namespace

// The pitch and weight that PRINT. [B] FX-80 User's Manual (1983) p. 272
// Table F-4 (page image): Elite over Proportional over Emphasized over
// Compressed, Proportional over Script and Double-Strike; "the one of lesser
// priority is masked (not cancelled)"; "Proportional characters are always
// printed in Emphasized". style_ keeps what the guest asked for.
uint16_t ImageWriter::effectiveStyle() const
{
    unsigned s = style_;
    if (modelProfile().lineage != IwLineage::EscP) return style_;
    constexpr unsigned kScripts = kStyleSuperscript | kStyleSubscript;
    // [B] Epson MX Printer Manual with Graftrax-Plus (1982) App. T p. T-1
    // (text layer): no script in Enlarged or Emphasized; it comes back after.
    if (model_ == IwModel::EpsonMX80Graftrax && (s & (kStyleDoubleWidth | kStyleBold)))
        s &= ~kScripts;
    if (cpi_ == 12.0)
        s &= ~unsigned(kStyleProp | kStyleBold | kStyleCondensed);
    else if (s & kStyleProp)
        s = (s | kStyleBold) & ~unsigned(kStyleCondensed | kStyleDoubleStrike |
                                         kStyleSuperscript | kStyleSubscript);
    else if (s & kStyleBold)
        s &= ~unsigned(kStyleCondensed);
    // [B] FX Series vol. 2 p. 278 (text layer): "Either type of Script is
    // printed in Double-Strike"; RX manual § E and p. 3-23 (OCR): the same.
    if (s & kScripts) s |= kStyleDoubleStrike;
    return static_cast<uint16_t>(s);
}

// One of the seven densities of `ESC *`, which ESC K / L / Y / Z name as 0-3
// until ESC ? reassigns them. Past the right margin the columns are eaten:
// [B] FX-80 User's Manual (1983) p. 276 (OCR), the printer "prints one
// complete line of graphics ... and ignores everything else until the
// graphics requirement is filled".
void ImageWriter::setupEpsonBitImage(uint8_t mode, uint32_t columns)
{
    // [F] MX and RX graphics speed: half the draft rate. Time ESC K
    // and L on each. The 2:1 ratio in the Graftrax-80 changes, p. 21,
    // is for a different firmware (ESC J is graphics there).
    bitGraph_.ips             = model_ == IwModel::EpsonFX80
                              ? fxGraphicsIps(mode) : modelProfile().draftCps / 20.0;
    const int dotsPerInch     = epsonStarDpi(mode);
    bitGraph_.horizDens       = static_cast<uint16_t>(dotsPerInch);
    bitGraph_.vertDens        = 72;          // 8 of the 9 wires, 1/72 in apart
    // [B] FX-80 (1983) Table 13-1 p. 148 and ESC/P Reference R-67.
    // Select by effective mode, including ESC ? reassignments.
    bitGraph_.adjacent        = mode != 2 && mode != 3;
    bitGraph_.column[0]       = 0;           // no previous strike in this run
    bitGraph_.bytesColumn     = 1;
    bitGraph_.remBytes        = columns;
    bitGraph_.readBytesColumn = 0;
    bitGraph_.msbTop          = true;        // ESC/P: bit 7 is the TOP dot
    bitGraph_.swallow         = false;
}

// Codes 160-254 are 32-126 in italics on the Graftrax-Plus, FX-80 and RX-80.
// [B] FX Series vol. 1, the code table: "160 to 254 Italic character set"; vol.
// 2 p. 309: "If you get Italic characters when you RUN this, you are using an
// 8-bit system"; RX-80 manual ch. 3 and MX Graftrax-Plus ch. 7 the same (text).
// It takes a card that sends the eighth bit (setEighthDataBit), or ESC >.
// [B] FX-80 User's Manual (1983) p. 77 (page image): even with ESC >
// set, the FX recognises ESC codes and accepts 8-bit parameters. Binary
// bytes are handled by printCharInternal before reaching this parser.
bool ImageWriter::epsonItalicCode(uint8_t raw) const
{
    if (!modelHasEscP(kEscPItalics)) return false;
    const bool high = epsonHighBit_ == EpsonHighBit::On ||
                      (epsonHighBit_ == EpsonHighBit::AsSent && eighthDataBit_ && (raw & 0x80));
    const uint8_t c = raw & 0x7F;
    return high && c >= 0x20 && c < 0x7F;
}

bool ImageWriter::processEpsonChar(uint8_t ch)
{
    // "The previous byte was a CR we line-fed for" — only an LF landing
    // immediately after one counts as the guest supplying its own feed.
    //
    // processCommandChar() keeps the same latch, but it does so AFTER routing
    // here (processCommandChar's lineage switch comes first), so this head has to maintain its own copy. While
    // it did not, every CR+LF stream fed the platen twice per line — bands of
    // a screen dump landed 2/9" apart instead of the 1/9" they were computed
    // to abut at — and Auto mode could never latch off.
    const bool wasCrFed = crJustFed_;
    crJustFed_ = false;

    // ── Parameter collection ────────────────────────────────────────────
    if (epsonNeed_ > 0) {
        epsonParams_[epsonCount_++] = ch;
        if (--epsonNeed_ > 0) return true;
        execEpsonEscape();
        return true;
    }
    if (epsonSkip_ > 0) { --epsonSkip_; return true; }       // unsupported ESC ^ / ESC & data
    if (epsonListCmd_)  { epsonListByte(ch); return true; }  // ESC D / B / b list

    // ── ESC selects the command ─────────────────────────────────────────
    if (escSeen_) {
        escSeen_  = false;
        escCmd_   = ch;
        epsonCount_ = 0;

        // [B] MX Printer Manual with Graftrax-Plus p. 7-2 (ESC D) and
        // FX Series vol. 2 p. 292 (MX III, ESC K), page images: these
        // commands fail with the high bit forced on. [F] Drop the invalid
        // command like an unknown ESC. Check recovery with a printed suffix.
        if (model_ == IwModel::EpsonMX80Graftrax && epsonHighBit_ == EpsonHighBit::On &&
            (ch == 'D' || ch == 'K')) {
            escCmd_ = 0;
            return true;
        }

        switch (ch) {
        // No parameters.
        // [B] FX-80 User's Manual (1983) p. 96 (page image): ESC @ "resets the
        // form length to 11 inches and also sets the TOF to the current line";
        // the paper does not move. The real head also drops the unprinted
        // text of the current line; POM2 has already printed it.
        case 0x40: if (headLacks(model_, ch)) break;
                   resetPrinter(/*keepPaper=*/true);   return true;  // ESC @
        case 0x45: style_ |=  kStyleBold; updateMetrics();  return true;  // ESC E
        case 0x46: style_ &= ~kStyleBold; updateMetrics();  return true;  // ESC F
        case 0x47: if (headLacks(model_, ch)) break;
                   style_ |=  kStyleDoubleStrike;      return true;  // ESC G
        case 0x48: if (headLacks(model_, ch)) break;
                   style_ &= ~kStyleDoubleStrike;                    // ESC H
                   // [B] MX manual p. 6-8, FX vol. 2 p. 292: on the MX it ends the scripts too.
                   if (model_ == IwModel::EpsonMX80Graftrax)
                       style_ &= ~(kStyleSuperscript | kStyleSubscript);
                   return true;
        // Italics and the scripts arrived with Graftrax; on a bare MX-80
        // these fall through to `default`, i.e. dropped with their ESC.
        case 0x34: if (!modelHasEscP(kEscPItalics)) break;             // ESC 4
                   style_ |=  kStyleItalics;           return true;
        case 0x35: if (!modelHasEscP(kEscPItalics)) break;             // ESC 5
                   style_ &= ~kStyleItalics;           return true;
        case 0x54: if (!modelHasEscP(kEscPScripts)) break;             // ESC T
                   style_ &= ~(kStyleSuperscript |
                               kStyleSubscript);       return true;
        case 0x30: lineSpacing_ = 1.0 / 8.0;           return true;  // ESC 0
        case 0x31: if (headLacks(model_, ch)) break;
                   lineSpacing_ = 7.0 / 72.0;          return true;  // ESC 1
        case 0x32: lineSpacing_ = 1.0 / 6.0;           return true;  // ESC 2
        // Compressed stays set under Elite and comes back at ESC P: [B] FX
        // Series User's Manual vol. 1 (1984) p. 55 (page image).
        case 0x4D: if (headLacks(model_, ch)) break;                    // ESC M
                   cpi_ = 12.0; printRes_ = 2; definedUnit_ = 96; updateMetrics(); return true;
        case 0x50: if (headLacks(model_, ch)) break;                    // ESC P
                   cpi_ = 10.0; printRes_ = 1; definedUnit_ = 80; updateMetrics(); return true;
        case 0x0F: if (headLacks(model_, ch)) break;
                   style_ |=  kStyleCondensed; updateMetrics(); return true; // ESC SI
        case 0x0E: if (headLacks(model_, ch)) break;
                   epsonLineWide_ = true; style_ |= kStyleDoubleWidth; updateMetrics(); return true; // ESC SO
        case 0x4F: if (!modelHasEscP(kEscPSkipPerf)) break;            // ESC O
                   topMargin_ = 0.0; bottomMargin_ = pageHeightIn_;
                   return true;

        // The eighth bit: on, off, as sent. [B] FX Series vol. 2 pp. 285, 310
        // (text): "On the MX III and the FX"; not on the RX.
        case 0x3E: case 0x3D: case 0x23:
            if (model_ == IwModel::EpsonFX80 || model_ == IwModel::EpsonMX80Graftrax)
                epsonHighBit_ = ch == 0x3E ? EpsonHighBit::On
                              : ch == 0x3D ? EpsonHighBit::Off : EpsonHighBit::AsSent;
            return true;

        // One parameter.
        case 0x21:   // ESC ! n  master select
        case 0x2D:   // ESC - n  underline
        case 0x33:   // ESC 3 n  n/216 in line spacing
        case 0x41:   // ESC A n  n/72 in line spacing
        case 0x43:   // ESC C n  form length in lines (n = 0 → inches follow)
        case 0x4A:   // ESC J n  immediate n/216 in feed
        case 0x4E:   // ESC N n  skip-over-perforation
        case 0x52:   // ESC R n  international charset
        case 0x53:   // ESC S n  super/subscript
        case 0x57:   // ESC W n  expanded
        case 0x6A:   // ESC j n  reverse feed n/216 in
        // ESC l n (left margin) and ESC Q n (right margin) are the two the
        // header, DEV.md and printer_plan.md all claimed were "CONSUMED with
        // their parameters" and were not: they fell through to `default`,
        // which drops the ESC and the letter but NOT the count byte, so the
        // margin column number printed as a glyph — `ESC l 5` put a stray
        // ENQ-turned-space and `ESC Q 70` an 'F' into the text. Consuming
        // them is the whole point of listing an unimplemented command.
        case 0x51:   // ESC Q n  right margin, column n
        case 0x6C:   // ESC l n  left margin, column n
        // ESC p n — proportional spacing. It had NO case at all: the ESC and
        // the 'p' were dropped by `default` and `n` fell through to the text
        // path, so `ESC p CHR$(1)` printed a stray glyph and proportional
        // never engaged. `kEscPProportional` — then the whole difference
        // between the FX-80 profile and the RX-80's — was dead data with
        // nothing reading it (bug hunt #10).
        case 0x70:   // ESC p n  proportional spacing
        case 0x49: case 0x55: case 0x69: case 0x73:   // consumed, no effect
            epsonNeed_ = 1;
            return true;

        // Graphics: two count bytes then that many column bytes.
        case 0x4B: case 0x4C: case 0x59: case 0x5A:
            epsonNeed_ = 2;
            return true;

        // Lists ending on NUL or a non-ascending value (FX vol. 2 App. B):
        // ESC D horizontal tabs, ESC B vertical tabs, ESC b c VFU channel c.
        // They used to drop ESC and the letter and print every stop as text.
        case 0x44: case 0x42: case 0x62:
            epsonListCmd_     = ch;
            epsonListChannel_ = (ch == 0x62);
            epsonListPrev_    = -1;
            // ESC D NUL cancels every stop (ESC/P C-43) — an empty list is
            // NOT the power-on stops, hence the flag (PRN-3).
            if (ch == 0x44 && !headLacks(model_, ch)) { epsonHTabs_.clear(); epsonHTabsSet_ = true; }
            if (ch == 0x42 && !headLacks(model_, ch)) { epsonVTabs_.clear(); epsonVTabsSet_ = true; }
            return true;
        // Fixed-length commands with no effect here, CONSUMED so their bytes
        // never print: ESC / c (VFU channel), ESC % n 0 (RAM characters),
        // ESC $ / ESC \ (later ESC/P), ESC : 0 0 0 (copy ROM to RAM); ESC ? s n
        // (graphics letter), ESC e m n and ESC f m n (tabbing / skip, the
        // RX-80's alone) are acted on. ESC ^ d n1 n2 prints 2n bytes on the FX.
        // ESC & 0 c1 c2 (user characters, 12 bytes each) skips the body.
        case 0x2F:
            epsonNeed_ = 1;
            return true;
        case 0x3F: case 0x25: case 0x24: case 0x5C: case 0x65: case 0x66:
            epsonNeed_ = 2;
            return true;
        case 0x3A: case 0x5E: case 0x26:
            epsonNeed_ = 3;
            return true;

        // ESC * m n1 n2 — density byte then the count.
        case 0x2A:
            epsonNeed_ = 3;
            return true;

        default:
            break;
        }
        // Unknown ESC — or one this head has no hardware for, which the
        // firmware cannot tell apart from unknown. Dropped with its ESC, as
        // the manual says; any following bytes print as text, which is what
        // real iron does and what a driver aimed at the wrong head deserves
        // to look like.
        return true;
    }

    // ── Control characters ──────────────────────────────────────────────
    switch (ch) {
    case 0x1B: escSeen_ = true;                       return true;   // ESC
    case 0x0D:                                                        // CR
        curX_ = leftMargin_; endEpsonLineWide();
        if (!autoFeedActive()) return true;
        lineFeed();
        crJustFed_ = true;      // an LF right after this one is the guest's
        return true;            // own — see the LF case
    case 0x0A: endEpsonLineWide(); curX_ = leftMargin_;               // LF (ESC/P C-27: to the margin too)
        if (wasCrFed) {
            // CR+LF from the guest: it manages its own line feeds, so the
            // feed the CR just did was ours to give and this LF would
            // double-space. Swallow it — and in Auto mode stop feeding on CR
            // at all from here on. Same rule as the C. Itoh head's LF case.
            if (feedMode_ == AutoFeed::Auto && !feedLatchedOff_) {
                feedLatchedOff_ = true;
                if (trace_)
                    traceEvent("auto line-feed OFF — the guest sent its "
                               "own LF after a CR");
            }
            return true;
        }
        lineFeed();
        return true;
    case 0x0C:                                                        // FF
        // `newPage(true, …)`, NOT `formFeed()`. `formFeed()` is the host's
        // tear-off and carries its rule — "keep no sheet nothing was printed
        // on". A form feed in the DATA STREAM is paper
        // motion the guest asked for, and the C. Itoh head's FF case ejects
        // unconditionally for exactly that reason (pinned by
        // imagewriter_smoke's `ESC R 999 <FF>` case, which asserts all 999
        // sheets come out of a page that never had ink on it). Routing this
        // head's FF through the panel entry point made the same byte mean
        // two different things depending on which model was fitted: `"A" FF
        // FF "B" FF` is three sheets on an ImageWriter II and two on an
        // FX-80, so an ESC/P job's page count silently disagreed with the
        // PDF export and the print history.
        endEpsonLineWide(); newPage(true, true);
        return true;
    case 0x08: curX_ = std::max(leftMargin_, curX_ - 1.0 / actcpi_);  // BS
               return true;
    case 0x0E: epsonLineWide_ = true; style_ |= kStyleDoubleWidth; updateMetrics(); return true; // SO
    case 0x14: endEpsonLineWide(); return true;                         // DC4
    case 0x0F: style_ |= kStyleCondensed;  updateMetrics(); return true;  // SI
    case 0x12: style_ &= ~kStyleCondensed; updateMetrics(); return true;  // DC2
    case 0x09: epsonTab();          return true;                        // HT
    case 0x0B: epsonVerticalTab();  return true;                        // VT
    case 0x07: case 0x11: case 0x13: case 0x18: case 0x7F:
        return true;                                   // BEL/DC1/DC3/CAN/DEL
    default:
        // FX vol. 2 App. B: the other codes below $20 (NUL included — it ends
        // ESC D/B lists and is otherwise ignored) are NOT printed unless
        // ESC I 1. They used to draw CP437 art and move the head.
        return ch < 0x20;
    }
}

// HT: the next stop right of the head, measured from the left margin. Power-on
// stops are every 8 Pica columns (FX-80 ch. 9); ignored when there is none, or
// it is past the right margin (ESC/P C-43).
void ImageWriter::epsonTab()
{
    // [B] MX-80 Type II manual p. 58 (page image): "The first 12 tab stops per line are
    // recognized"; "In enlarged character mode, the tabulation is not effective."
    if (model_ == IwModel::EpsonMX80 && (style_ & kStyleDoubleWidth)) return;
    const double rel = curX_ - leftMargin_ + 1e-9;
    double next = -1.0;
    if (!epsonHTabsSet_) {
        next = (std::floor(rel / 0.8) + 1.0) * 0.8;
    } else {
        const double unit = model_ == IwModel::EpsonMX80Graftrax ? 1.0 / actcpi_ : 1.0;
        for (double t : epsonHTabs_) if (t * unit > rel) { next = t * unit; break; }
    }
    if (next < 0.0 || leftMargin_ + next >= rightMargin_) return;
    curX_ = leftMargin_ + next;
}

// VT: CR, then the next vertical stop from top of form; past the last, top
// of the next form. Power-on stops every 2 lines at 1/6"; after ESC B NUL
// there are none and VT is a plain CR (ESC/P C-45). Ends one-line SO.
// [B] FX Series vol. 2 p. 289 (page image): "On the MX III, prints a line
// feed"; MX-80 Type II manual p. 57 (page image): without ESC B stops "the VT
// code behaves like the LF code".
void ImageWriter::epsonVerticalTab()
{
    endEpsonLineWide();
    curX_ = leftMargin_;
    if (isMx(model_) && epsonVTabs_.empty()) { lineFeed(); return; }
    if (epsonVTabsSet_ && epsonVTabs_.empty()) return;
    const double rel = curY_ - topMargin_ + 1e-9;
    double next = -1.0;
    if (!epsonVTabsSet_) {
        next = (std::floor(rel / (2.0 / 6.0)) + 1.0) * (2.0 / 6.0);
    } else {
        for (double t : epsonVTabs_) if (t > rel) { next = t; break; }
    }
    if (next < 0.0 || topMargin_ + next > bottomMargin_ - lineSpacing_) {
        newPage(true, true);
        return;
    }
    if (sound_) sound_->paperFeed(topMargin_ + next - curY_);
    curY_ = topMargin_ + next;
    syncPaper(false);
}

// One byte of an ESC D / ESC B / ESC b list. NUL, or a value not above the
// previous one, ends it (and is consumed). At most 32 horizontal and 16
// vertical stops; set in the CURRENT pitch / line spacing.
void ImageWriter::epsonListByte(uint8_t ch)
{
    if (epsonListChannel_) { epsonListChannel_ = false; return; }   // ESC b channel
    const int v = ch;
    // [B] FX Series vol. 2 p. 291 (page image), the MX III: "The positions of
    // horizontal tabs change with subsequent changes in pitch, and zero is the
    // terminator character". Graftrax-Plus manual ch. 9 (text): 128 as well, and
    // 28 stops. So columns here, in order.
    if (epsonListCmd_ == 0x44 && model_ == IwModel::EpsonMX80Graftrax) {
        if (v == 0 || v == 128) { epsonListCmd_ = 0; return; }
        if (epsonHTabs_.size() < 28)
            epsonHTabs_.insert(std::upper_bound(epsonHTabs_.begin(), epsonHTabs_.end(), double(v)), v);
        return;
    }
    if (v == 0 || v <= epsonListPrev_) {
        epsonListCmd_ = 0;
        return;
    }
    epsonListPrev_ = v;
    if (epsonListCmd_ == 0x44) {
        if (!headLacks(model_, 0x44) && epsonHTabs_.size() < (model_ == IwModel::EpsonMX80 ? 12u : 32u)) epsonHTabs_.push_back(v / actcpi_);
    } else if (epsonListCmd_ == 0x42 && !headLacks(model_, 0x42)) {
        // The Type II keeps the first 8 (its manual p. 61, page image).
        if (epsonVTabs_.size() < (model_ == IwModel::EpsonMX80 ? 8u : 16u))
            epsonVTabs_.push_back(v * lineSpacing_);
    }
    // ESC b (channels 1-7) has no VT selector here; channel 0 is ESC B.
}

double ImageWriter::lineEnd() const
{
    if (modelProfile().lineage != IwLineage::EscP || epsonRightSet_ ||
        !(effectiveStyle() & kStyleCondensed)) return rightMargin_;
    return std::min(rightMargin_, kHomeX + 132.0 / 17.16);
}

void ImageWriter::execEpsonEscape()
{
    const uint8_t p0 = epsonParams_[0];
    const int leastLine = actcpi_ > 17.0 ? 4 : actcpi_ > 11.0 ? 3 : 2;   // ESC l, ESC Q

    // A head that lacks the command still had to COLLECT its parameters —
    // they were already consumed by the time we know — so the gate is here,
    // after collection, rather than in the arming switch. The bytes vanish
    // instead of printing, which is the one place this diverges from real
    // iron and does so on purpose: an MX-80 fed `ESC ! 0x08` printed "!" and
    // a backspace-ish control, and reproducing THAT is noise, not diagnosis.
    static constexpr struct { uint8_t cmd; uint32_t feature; } kEscPGates[] = {
        { 0x21, kEscPMasterSelect },   // ESC ! — the FX-80 alone
        { 0x53, kEscPScripts     },    // ESC S
        { 0x4E, kEscPSkipPerf    },    // ESC N
        { 0x2A, kEscPGraphicsStar },   // ESC *
        { 0x70, kEscPProportional },   // ESC p — RX-80 and MX-80 have none
    };
    bool lacks = headLacks(model_, escCmd_);
    for (const auto& g : kEscPGates)
        if (g.cmd == escCmd_ && !modelHasEscP(g.feature)) lacks = true;
    if (lacks) {
        // Graphics is the case that matters: dropping the command while its
        // DATA bytes still stream would print a screenful of them. The count
        // has already been parsed, so consume the body and print nothing.
        if (escCmd_ == 0x59 || escCmd_ == 0x5A) {
            const uint32_t cols = static_cast<uint32_t>(epsonParams_[0]) |
                                  (static_cast<uint32_t>(epsonParams_[1]) << 8);
            setupEpsonBitImage(0, cols);
            bitGraph_.swallow = true;
        } else if (escCmd_ == 0x2A) {
            const uint32_t cols = static_cast<uint32_t>(epsonParams_[1]) |
                                  (static_cast<uint32_t>(epsonParams_[2]) << 8);
            setupEpsonBitImage(0, cols);
            bitGraph_.swallow = true;
        }
        epsonCount_ = 0;
        escCmd_     = 0;
        return;
    }

    switch (escCmd_) {
    case 0x21: {                                   // ESC ! n  master select
        // [B] FX-80 User's Manual (1983) p. 62 Table 5-2 (page image): 1
        // elite, 4 compressed, 8 emphasized, 16 double-strike, 32 expanded;
        // 2, 64 and 128 are not used, adding one "has no effect". pp. 60 and
        // 64 (page images): it "affects only these modes"; an italic,
        // underline or script set before it stays. The manual's own letters
        // (`ESC !@`, `ESC !A`) carry the unused 64.
        style_ &= ~(kStyleCondensed | kStyleBold | kStyleDoubleStrike |
                    kStyleDoubleWidth);
        cpi_ = (p0 & 0x01) ? 12.0 : 10.0;
        printRes_    = (p0 & 0x01) ? 2 : 1;
        definedUnit_ = (p0 & 0x01) ? 96 : 80;
        if (p0 & 0x04) style_ |= kStyleCondensed;
        if (p0 & 0x08) style_ |= kStyleBold;
        if (p0 & 0x10) style_ |= kStyleDoubleStrike;
        epsonWide_ = (p0 & 0x20) != 0; if (epsonWide_ || epsonLineWide_) style_ |= kStyleDoubleWidth;
        updateMetrics();
        break;
    }
    case 0x2D:                                     // ESC - n  underline
        if (p0 & 0x01) style_ |=  kStyleUnderline;
        else           style_ &= ~kStyleUnderline;
        break;
    case 0x33:                                     // ESC 3 n  n/216 in
        // The Type II MX-80 has none (headLacks). [F] What it prints for the
        // two bytes is unknown: they are swallowed here.
        lineSpacing_ = static_cast<double>(p0) / 216.0;
        break;
    case 0x41:                                     // ESC A n  n/72 in
        // [B] MX-80 Type II manual p. 60 (page image): n is 1 to 85 and
        // "transferred in the form of a 7-bit binary number". [B] FX Series
        // vol. 1 (1984) p. 97 (page image): the FX too, "At 128 the sequence
        // starts again, with 128 giving the same result as 0"; its example
        // sends n + 128. The MX Graftrax-Plus and RX manuals give 1-85 only:
        // [F] above 127 they are taken as their neighbours.
        lineSpacing_ = static_cast<double>(std::min<int>(p0 & 0x7F, 85)) / 72.0;
        break;
    case 0x4A:                                     // ESC J n  immediate feed
        curY_ += static_cast<double>(p0) / 216.0;
        // Same bottom-of-page rule as lineFeed()/VT: without it, a
        // graphics job pacing itself with `ESC J 24` between bands (the
        // standard ESC/P idiom — it leaves line spacing alone) walked
        // curY_ past the bottom margin and fillDots then clipped every
        // following band silently until the next CR/LF-driven eject.
        // Only with the skip on: else the paper moves n/216 inch and no more ([B] FX vol. 2 p. 276).
        if (bottomMargin_ < pageHeightIn_ - 1e-9 && curY_ > bottomMargin_ - lineSpacing_ + 1e-9)
            newPage(true, false);
        else { if (curY_ >= 0.0) normaliseForm(); syncPaper(false); }
        break;
    case 0x6A:                                     // ESC j n  reverse feed
        // Above the top of form too, which ESC C or ESC @ can leave in the
        // middle of the sheet; syncPaper stops at the paper still attached.
        curY_ -= static_cast<double>(p0) / 216.0;
        syncPaper(false);
        break;
    case 0x43: {                                   // ESC C n  form length
        // n = 0 means "the NEXT byte is a length in inches" — a second
        // parameter, so re-arm rather than committing a zero-length page,
        // which would eject on every line feed.
        if (p0 == 0 && epsonCount_ == 1) { epsonNeed_ = 1; return; }
        const double len = (epsonCount_ >= 2)
                               ? static_cast<double>(epsonParams_[1])
                               : static_cast<double>(p0) * lineSpacing_;
        // [B] FX Series User's Manual vol. 2 (1984) p. 296 (page image): the
        // top of form is where the head is "when you change the form length
        // with either format of ESCape C".
        setTopOfForm();
        // [B] MX-80 Type II manual p. 61 (page image): "The VT setting is
        // cancelled by input of 'ESC C + n' code". The other heads: not checked.
        if (model_ == IwModel::EpsonMX80) epsonVTabs_.clear();
        // Clamped to the PHYSICAL sheet, not to kMaxPaperLengthIn: a 14"
        // fanfold driver on a Letter tray once lost ~3" of every page. The
        // C. Itoh head no longer needs the clamp — its forms run across the
        // perforations (ImageWriter_Paper.cpp) — but this head's page model
        // was not reviewed against an FX-80 manual for it, so it keeps it.
        pageHeightIn_ = std::clamp(len, 1.0, defaultPageHeight_);
        bottomMargin_ = pageHeightIn_;
        topMargin_    = 0.0;
        break;
    }
    case 0x4E: {                                   // ESC N n  skip perforation
        // [B] FX-80 User's Manual (1983) p. 108 (OCR): n is 1..127 AND less than
        // the form length; otherwise ESC N is ignored. Honour that: an n at or
        // past the form length collapses the bottom margin to zero, and
        // lineFeed() then ejects a blank sheet on EVERY feed — the same
        // failure the C. Itoh head's `ESC H 0000` guard prevents.
        const double skip = static_cast<double>(p0) * lineSpacing_;
        if (p0 == 0 || p0 > 127 || skip >= pageHeightIn_) break;
        bottomMargin_ = pageHeightIn_ - skip;
        break;
    }
    case 0x52: {                                   // ESC R n  charset
        // [B] MX-80 Type II manual p. 65 (page image): 0 USA, 1 France,
        // 2 Germany, 3 England, 4 Denmark, 5 Sweden, 6 Italy, 7 Spain. The
        // later sets (FX 8, RX 8-10) have no charset row and print as USA.
        static constexpr uint8_t kEpsonToSwitchA[13] = {
            0, 6, 4, 3, 2, 5, 1, 7, 0, 0, 0, 0, 0
        };
        const uint8_t idx = (p0 < 13) ? kEpsonToSwitchA[p0] : 0;
        switcha_ = static_cast<uint8_t>((switcha_ & ~kSwitchACharsetMask) | idx);
        // Only the CHARSET half of updateSwitch() belongs to this head. The
        // other half re-derives the page window from the C. Itoh perforation
        // switch B-3, which an FX-80 has no equivalent of — it spells the
        // same thing ESC N / ESC O. So selecting a character set silently
        // cancelled a skip-over-perforation the driver had already set, and
        // the form came back an inch longer for the rest of the job.
        const double keepTop = topMargin_, keepBottom = bottomMargin_;
        updateSwitch();
        topMargin_ = keepTop;
        bottomMargin_ = keepBottom;
        break;
    }
    case 0x53:                                     // ESC S n  super/subscript
        style_ &= ~(kStyleSuperscript | kStyleSubscript);
        // [B] MX manual pp. 3-3 and 6-6 (text layer): 0 is superscript, "All
        // other values" subscript, and ESC T leaves Double-Strike on. The RX
        // (p. 3-22) and FX take 0 / 48 and 1 / 49.
        if (model_ == IwModel::EpsonMX80Graftrax) {
            style_ |= (p0 ? kStyleSubscript : kStyleSuperscript) | kStyleDoubleStrike;
            break;
        }
        style_ |= (p0 & 0x01) ? kStyleSubscript : kStyleSuperscript;
        break;
    case 0x57:                                     // ESC W n  expanded
        epsonWide_ = (p0 & 0x01) != 0;
        if (!epsonWide_) epsonLineWide_ = false;   // ESC W 0 also cancels SO (FX-80 p. 56)
        style_ = (epsonWide_ || epsonLineWide_) ? (style_ | kStyleDoubleWidth) : (style_ & ~kStyleDoubleWidth);
        updateMetrics();
        break;
    case 0x70:                                     // ESC p n  proportional
        // The Epson bank is monospaced, so the ADVANCE is unchanged — what
        // this buys is that the parameter byte stops printing as text and
        // that the state the status line (and any future proportional bank)
        // reads is the state the guest asked for.
        if (p0 & 0x01) style_ |=  kStyleProp;
        else           style_ &= ~kStyleProp;
        updateMetrics();
        break;

    // Graphics. `ESC K/L/Y/Z n1 n2` and `ESC * m n1 n2` differ only in where
    // the density comes from; the count is TWO BINARY BYTES, low first —
    // not the four ASCII digits the C. Itoh family uses.
    case 0x4B: case 0x4C: case 0x59: case 0x5A: {
        // [B] MX manual p. 12-2 (text layer): n2 above 7 is "interpreted MODULO
        // 8"; FX vol. 2 p. 292: so does the RX, the FX does not. An Apple II
        // that sends n2 with bit 7 set gets its picture. MX p. 6-9: graphics
        // cancel a script, Double-Strike stays.
        const bool mx = model_ == IwModel::EpsonMX80Graftrax;
        const uint8_t n2 = mx || model_ == IwModel::EpsonRX80
                         ? epsonParams_[1] & 0x07 : epsonParams_[1];
        if (mx) style_ &= ~(kStyleSuperscript | kStyleSubscript);
        const uint32_t cols = static_cast<uint32_t>(epsonParams_[0]) |
                              (static_cast<uint32_t>(n2) << 8);
        setupEpsonBitImage(epsonGfxMode_[epsonGfxLetter(escCmd_)], cols);
        break;
    }
    // [B] FX Series User's Manual vol. 1 (1984) pp. 150-151 (page images):
    // ESC ? s n makes K, L, Y or Z one of the ESC * densities, 0 to 6. The
    // FX only here (vol. 2 p. 291 and ESC/P Reference p. T-32, page images: of
    // the RX, the RX-100).
    case 0x3F: {
        const int i = epsonGfxLetter(p0);
        if (model_ == IwModel::EpsonFX80 && i >= 0 && epsonParams_[1] <= 6)
            epsonGfxMode_[i] = epsonParams_[1];
        break;
    }
    case 0x2A: {                                   // ESC * m n1 n2
        const uint32_t cols = static_cast<uint32_t>(epsonParams_[1]) |
                              (static_cast<uint32_t>(epsonParams_[2]) << 8);
        setupEpsonBitImage(epsonParams_[0], cols);
        break;
    }

    // Margins, in columns of the current pitch from the power-on home (the
    // head's leftmost position, kHomeX) — setting either resets the tab
    // stops to their defaults (FX-80 p. 121). "The FX simply ignores impossible
    // settings" ([B] FX Series vol. 1 p. 117, page image): the least line is 2
    // columns in Pica, 3 in Elite, 4 in Compressed (p. 118), and a right margin
    // is at most 80, 96 or 137 (p. 116, text), a left one that less the least
    // line (vol. 2 p. 293). [F] That the RX-80 ignores rather than clamps.
    case 0x6C:                                     // ESC l n  left margin
        if (kHomeX + (p0 + leastLine) / actcpi_ > rightMargin_ + 1e-9) break;
        leftMargin_ = kHomeX + p0 / actcpi_;
        if (curX_ < leftMargin_) curX_ = leftMargin_;
        epsonHTabs_.clear(); epsonHTabsSet_ = false;
        break;
    case 0x51:                                     // ESC Q n  right margin
        if (p0 > std::lround(8.0 * actcpi_) ||
            kHomeX + (p0 - leastLine) / actcpi_ < leftMargin_ - 1e-9) break;
        rightMargin_ = std::min(pageWidthIn_, kHomeX + p0 / actcpi_);
        epsonRightSet_ = true;
        epsonHTabs_.clear(); epsonHTabsSet_ = false;
        break;
    case 0x66:                                     // ESC f m n  skip (RX-80)
        if (p0 == 0) {
            curX_ = std::min(rightMargin_, curX_ + epsonParams_[1] / actcpi_);
        } else {
            endEpsonLineWide();
            for (int i = 0; i < epsonParams_[1]; ++i) lineFeed();
        }
        break;
    case 0x65:                                     // ESC e m n  tab increment (RX-80)
        if (p0 == 0 && epsonParams_[1] > 0) {
            epsonHTabs_.clear(); epsonHTabsSet_ = true;
            for (int c = epsonParams_[1]; epsonHTabs_.size() < 32; c += epsonParams_[1])
                epsonHTabs_.push_back(c / 10.0);            // Pica columns
        } else if (p0 == 1 && epsonParams_[1] > 0) {
            epsonVTabs_.clear(); epsonVTabsSet_ = true;
            for (int l = epsonParams_[1]; epsonVTabs_.size() < 16; l += epsonParams_[1])
                epsonVTabs_.push_back(l * lineSpacing_);
        }
        break;
    case 0x5E: {                                   // ESC ^ d n1 n2
        // [B] FX Series vol. 1 pp. 152–154 and vol. 2 App. B:
        // FX and RX-100, not RX-80. Density is independent of ESC ?.
        const uint32_t cols = epsonParams_[1] | (uint32_t(epsonParams_[2]) << 8);
        if (model_ == IwModel::EpsonFX80 && p0 <= 1) {
            setupEpsonBitImage(p0, cols);
            bitGraph_.bytesColumn = 2;
            bitGraph_.remBytes = 2 * cols;
        } else {
            epsonSkip_ = 2 * cols;
        }
        break;
    }
    case 0x26:                                     // ESC & 0 c1 c2: 12 bytes a char
        if (epsonParams_[2] >= epsonParams_[1])
            epsonSkip_ = 12u * (epsonParams_[2] - epsonParams_[1] + 1u);
        break;

    default:
        break;                                     // consumed, no effect
    }

    epsonCount_ = 0;
    escCmd_     = 0;
}

} // namespace pom2
