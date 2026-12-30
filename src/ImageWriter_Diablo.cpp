// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// ImageWriter_Diablo.cpp — the Diablo 630 command set (the LaserWriter's
// daisywheel emulation mode), one of the three grammars over the shared
// ImageWriter mechanism. Moved out of ImageWriter.cpp unchanged (2026-12-09)
// so that file holds the C. Itoh head.

#include "ImageWriter.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace pom2 {

// ─────────────────────────────────────────────────────────────────────────
// Diablo 630 — the LaserWriter's daisywheel emulation mode
// ─────────────────────────────────────────────────────────────────────────
//
// A THIRD grammar over the same mechanism, on the precedent the FX-80 set:
// the page, dot plotter, margins, paper, pacing, PDF export and print history
// below the command layer are the ones every other head uses. What is
// genuinely different is the model of motion. A daisywheel has no pitch and no
// line spacing — it has an HMI and a VMI, indices in 1/120 and 1/48 inch that
// the driver sets explicitly — and it has no graphics commands whatsoever.
//
// This is what made the LaserWriter reachable from an Apple II at all without
// PostScript: the back-panel switch offered Diablo 630 emulation so software
// with a 630 driver (which was most word processors, the 630 being the
// daisywheel of the era) could print text over the serial port. POM2 receives
// exactly that stream — through the Super Serial Card's printer tap, which is
// the transport a real LaserWriter hung off.
//
// DELIBERATELY CONSERVATIVE. Only the commands whose encoding is unambiguous
// are decoded; everything else falls through to "unknown ESC, dropped with its
// ESC", which is what the firmware itself did. That is the safer error on this
// grammar: guessing a parameter COUNT wrong does not lose a command, it prints
// the parameter as a character and desynchronises the rest of the job. The
// LaserWriter's emulation was a subset of the real 630 anyway, so a
// conservative subset is closer to the machine than an eager one.
//
// The parameter counts are no longer guessed. [B] Diablo's own
// `90440-00A Model 630/630ECS API Interface Manual, Rev A (12/82)` settles
// every one of them (fetched 2026-11-01 from bitsavers, pdf/diablo/printer/630;
// § 3.5 is the command summary, p. 3-12/3-13):
//
//   § 3.9.4.1  HMI = (ASCII character - 1) x 1/120"  via ESC US n
//   § 3.9.4.2  VMI = (ASCII character - 1) x 1/48"   via ESC RS n
//   § 3.9.4.3  ESC FF n sets lines per page to n ITSELF (not n-1), 1..126
//   § 3.13.1   ESC HT n: Horizontal Position = (n - 1) x HMI, leftmost = 1
//   § 3.13.2   ESC VT n: Vertical Position   = (n - 1) x VMI, top line = 1
//   p. 3-13    ESC L / ESC T take NO parameter (lower / top page margin here)
//   § 3.24.4   bold overprint is ESC O, cleared by CR, ESC & or ESC X
//   § 3.24.11  ESC X cancels the WP modes but NOT proportional space
//
// so an older comment here that called ESC FF n and ESC L undecidable is gone:
// both are decoded, the way the manual writes them.
//
// Still not decoded, and why: ESC 3 / ESC 4 (HyPlot graphics, API-2 only) —
// [B] Apple LaserWriter Reference (1988) p. 71 (page image) lists "HY-Plot",
// print suppression and the extended character set as unsupported. ESC % /
// ESC N (carriage settling time, § 3.24.6): no time to spend. Its Table 3-5,
// p. 67 (page image), is what the emulation takes: ESC = and ESC M are in it
// and are missing here; ESC P / Q, ESC / < > and ESC Y / Z are not in it. Dropped too:
// ESC 5 / 6 / `/` / < / > (print direction), ESC 7 (print suppression, which
// prints spaces up to the next CR), ESC A / B (ribbon colour), ESC Y / Z (the
// two extra wheel characters), ESC = / M (centring, justification).

bool ImageWriter::processDiabloChar(uint8_t ch)
{
    // The effective advance for one character cell: the guest's HMI when it
    // set one, the pitch otherwise. Backspace and tabs both move by it.
    const double cell = (hmi_ > 0.0) ? hmi_ : 1.0 / actcpi_;

    const bool wasCrFed = crJustFed_;
    crJustFed_ = false;

    if (diabloNeed_ > 0) {
        diabloNeed_ = 0;
        params_[0]  = ch;
        execDiabloEscape();
        return true;
    }

    if (escSeen_) {
        escSeen_   = false;
        diabloCmd_ = ch;

        switch (ch) {
        // ── Margins and tabs, all set at the CURRENT position ───────────
        case '9': leftMargin_   = curX_;                     return true;
        case '0': rightMargin_  = curX_;                     return true;
        case 'T': if (pageHoldsALine(curY_, bottomMargin_)) topMargin_ = curY_;   // PRN-4
                  return true;
        case 'C': topMargin_    = 0.0;                                  // clear
                  bottomMargin_ = pageHeightIn_;             return true;
        case '1': // Set a tab here. Kept sorted so the HT scan is a
                  // straight walk, deduplicated so setting the same stop
                  // twice does not make HT stall on it, and CAPPED: a real
                  // 630's rack is one bit per column position, and the two
                  // other heads bound theirs at 32/16 for the reason stated
                  // over `kMaxPages` — "a guest that form-feeds in a loop
                  // must not exhaust host RAM". These two were unbounded,
                  // and `ESC 1`/`ESC -` cost no mechanism time, so a guest
                  // could push ~500 k stops a second on the UI thread.
                  if (diabloTabs_.size() < kMaxDiabloTabs &&
                      std::find_if(diabloTabs_.begin(), diabloTabs_.end(),
                          [&](double t) { return std::fabs(t - curX_) < 1e-9; })
                      == diabloTabs_.end()) {
                      diabloTabs_.insert(
                          std::lower_bound(diabloTabs_.begin(), diabloTabs_.end(), curX_),
                          curX_);
                  }
                  return true;
        case '8': // Clear the tab at the current position, if there is one.
                  diabloTabs_.erase(
                      std::remove_if(diabloTabs_.begin(), diabloTabs_.end(),
                          [&](double t) { return std::fabs(t - curX_) < 1e-9; }),
                      diabloTabs_.end());
                  return true;
        case '2': diabloTabs_.clear(); diabloVTabs_.clear(); return true;   // all tabs, H and V
        case '-': // Vertical tab here — same cap and same dedup as `ESC 1`.
                  // This one had NEITHER, and re-sorted the whole vector on
                  // every insert: `1B 2D` in a loop grew it without limit at
                  // O(N^2) on the UI thread, which stops the window painting
                  // (cancel button included) within seconds.
                  if (diabloVTabs_.size() < kMaxDiabloVTabs &&
                      std::find_if(diabloVTabs_.begin(), diabloVTabs_.end(),
                          [&](double t) { return std::fabs(t - curY_) < 1e-9; })
                      == diabloVTabs_.end()) {
                      diabloVTabs_.insert(
                          std::lower_bound(diabloVTabs_.begin(), diabloVTabs_.end(), curY_),
                          curY_);
                  }
                  return true;
        case 'L': // Bottom margin here; the same floor as ESC FF n (PRN-4):
                  // sent at home, it left no line and every LF ejected.
                  if (pageHoldsALine(topMargin_, curY_ + lineSpacing_))
                      bottomMargin_ = curY_ + lineSpacing_;
                  return true;

        // ── Styles ─────────────────────────────────────────────────────
        case 'E': style_ |=  kStyleUnderline;                return true;
        case 'R': style_ &= ~kStyleUnderline;                return true;
        case 'O': style_ |=  kStyleBold; diabloShadow_ = false; return true;
        case '&': style_ &= ~kStyleBold; diabloShadow_ = false; return true;
        // Shadow print: [B] LaserWriter Reference p. 67 (page image), "Set
        // shadow printing on (offset overstrike)"; 90440-00A § 3.24.5: struck
        // twice 1/120" apart, HMI unchanged, ended by CR, ESC & or ESC X; it
        // and bold "are mutually exclusive" (the last one asked for wins here).
        case 'W': style_ &= ~kStyleBold; diabloShadow_ = true;  return true;
        // Proportional spacing on / off. The unit matters as much as the
        // style bit: a proportional glyph advances by its OWN escapement
        // (glyphAdvance), and that escapement is quoted in the dot unit the
        // pitch command established. The 630 emulation powers up at the
        // profile's fixed pitch (1/80"), and dividing the ROM's escapements
        // by that gave every glyph ~1.8× its width — about 5 cpi. The bank
        // it draws from is the C. Itoh proportional face, whose widths are
        // the `ESC p` unit — 1/144", the 10 cpi proportional pitch, which is
        // also the pitch this head comes up in. ESC Q hands the unit back to
        // the profile with the style.
        case 'P': style_ |=  kStyleProp;  definedUnit_ = 144;
                  updateMetrics();                           return true;
        case 'Q': style_ &= ~kStyleProp;
                  definedUnit_ = modelProfile().defaultUnit;
                  updateMetrics();                           return true;

        // ESC S — "Set HMI to value defined by setting of SPACING switch"
        // (API § 3.5, p. 3-13). § 3.9.4.1 says what that means: "While the
        // terminal is in remote HMI mode, the SPACING switch is ignored. An
        // ESC S sequence will return control of HMI to the SPACING switch."
        // POM2's SPACING switch is the model profile's pitch, which is what
        // hmi_ == 0 selects. The table also lists proportional space as
        // "cleared by ESC S", so this is ESC Q's job plus the HMI release.
        // It used to be dropped, which left a driver that tightened the HMI
        // for one passage printing the whole rest of the job at that HMI.
        case 'S': hmi_ = 0.0;
                  style_ &= ~kStyleProp;
                  definedUnit_ = modelProfile().defaultUnit;
                  updateMetrics();                           return true;

        // ESC X — "Cancel all WP modes except Proportional Space"
        // (§ 3.24.11): Auto Underscore, Bold Overprint, Shadow Print, Program
        // Mode, Offset Selection, Auto Justify and Auto Center go; increased
        // carriage settling time and proportional space stay. Of those, POM2
        // models underline, bold and shadow, so those are what it clears — and
        // note it does NOT touch kStyleProp, which is the whole point of the
        // section's last sentence.
        case 'X': style_ &= ~(kStyleUnderline | kStyleBold); diabloShadow_ = false; return true;

        // ── Fractional and reverse motion ──────────────────────────────
        // [F] An odd VMI: the 630 moves "one increment (1/48 inch) less than 1/2
        // line" ([B] 90440-00A § 3.15 p. 3-23, page image), a wording that gives
        // no whole step either; here half the VMI, exactly.
        case 'U':                                        // half line feed
            curY_ += lineSpacing_ / 2.0;
            if (curY_ > bottomMargin_ - lineSpacing_ + 1e-9) newPage(true, false);
            else syncPaper(false);
            return true;
        case 'D':                                        // reverse half feed
            curY_ = std::max(topMargin_, curY_ - lineSpacing_ / 2.0);
            return true;
        case 0x08:                                       // ESC BS: back 1/120 in
            // [B] 90440-00A § 3.24.7 (text layer): "The sequence ESC BS will
            // produce a 1/120" backspace movement of the carriage."
            curX_ = std::max(leftMargin_, curX_ - 1.0 / 120.0);
            return true;
        case 0x0A:                                       // ESC LF: reverse
            curY_ = std::max(topMargin_, curY_ - lineSpacing_);
            return true;

        // ── One parameter ──────────────────────────────────────────────
        case 0x1E:   // ESC RS n — VMI, (n-1)/48 in
        case 0x1F:   // ESC US n — HMI, (n-1)/120 in
        case 0x09:   // ESC HT n — absolute horizontal tab
        case 0x0B:   // ESC VT n — absolute vertical tab
        case 0x0C:   // ESC FF n — lines per page
        // ESC CR P (Remote RESET) and ESC SUB I (Initialize) — the parameter
        // decides, and `execDiabloEscape` acts on it.
        case 0x0D: case 0x1A:
        // One byte, consumed, not modelled (630 SPI / ECS): it used to print.
        // DC1 offset selection (§ 3.24.2), SYN, SO print-wheel download /
        // program mode (§ 3.24.8), EM feeder control (§ 3.26, API-2 only),
        // CAN print-speed timing (§ 3.28). Not `.`: the 630's HyPlot plot
        // character takes a byte, but the LaserWriter's ESC . is "Set normal
        // printing mode", alone ([B] LaserWriter Reference p. 67, page image).
        case 0x11: case 0x16: case 0x0E: case 0x19:
        case 0x18:
            diabloNeed_ = 1;
            return true;

        default:
            // Unknown, or a 630 command this emulation never carried.
            // Dropped with its ESC; anything after it prints, which is what
            // the firmware did.
            return true;
        }
    }

    switch (ch) {
    case 0x1B: escSeen_ = true;                              return true;
    case 0x08:                                               // BS
        // The 630 had no bold wheel: a driver printed the character, backed
        // up one HMI and printed it again. On the LaserWriter those "do not
        // appear as bold" ([B] its Reference p. 71, page image); nor here, the
        // same dots land on the same ink.
        curX_ = std::max(leftMargin_, curX_ - cell);
        return true;
    case 0x09: {                                             // HT
        for (double t : diabloTabs_) {
            if (t > curX_ + 1e-9) { curX_ = std::min(t, rightMargin_); return true; }
        }
        // [B] Diablo 90440-00A § 3.13.3 p. 3-22 (page image): with no stop to
        // the right "the carriage will not move". [F] The LaserWriter's own
        // emulation of the 630. Settled by: a tab past the last stop there.
        return true;
    }
    case 0x0D:                                               // CR
        curX_ = leftMargin_;
        // § 3.24.4: bold overprint ends at CR, as does shadow print
        // (§ 3.24.5). Auto Underscore does NOT — § 3.24.3 has CR
        // draw the underscore and return the carriage, and says the mode is
        // "cancelled by either sequence ESC R or ESC X", so kStyleUnderline
        // deliberately survives this line.
        style_ &= ~kStyleBold; diabloShadow_ = false;
        if (!autoFeedActive()) return true;
        lineFeed();
        crJustFed_ = true;
        return true;
    case 0x0A:                                               // LF
        if (wasCrFed) {
            // The guest feeds its own lines: swallow this LF and, in Auto,
            // stop feeding on CR — as the other two heads do. A daisywheel
            // driver underlines and bolds by overprinting after a bare CR,
            // and that pass landed a line low here (bug hunt 2026-10-23).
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
    case 0x0C:                                               // FF
        // Same rule as the other two heads: a form feed in the data stream
        // is paper motion, to the next top of form; `formFeed()` is the
        // host's tear-off and its "keep no blank sheet" rule belongs there.
        newPage(true, true);
        return true;
    case 0x0B:                                               // VT: next ESC - stop
        for (double t : diabloVTabs_)
            if (t > curY_ + 1e-9) { curY_ = std::min(t, bottomMargin_); break; }
        syncPaper(false);
        return true;
    default:
        break;
    }
    // NUL and DEL are "ignored in all modes"; BEL is the buzzer, SO/SI the ECS
    // character sets, DC1-DC4 / ETX / ACK protocol: none is ever printed (630
    // SPI § 3.2-3.13). Unlisted ones used to come out as glyphs.
    return ch < 0x20 || ch == 0x7F;
}

void ImageWriter::execDiabloEscape()
{
    const uint8_t p0 = params_[0];

    switch (diabloCmd_) {
    case 0x1F:                                     // ESC US n: HMI (n-1)/120 in
        // n = 1 is a LEGAL zero motion — a driver stacks accents with it. The
        // shared advance reads hmi_ <= 0 as "no override", so zero is a
        // vanishing step instead (and still never loops against the wrap).
        hmi_ = (p0 > 1) ? static_cast<double>(p0 - 1) / 120.0 : 1e-9;
        break;
    case 0x1E:                                     // ESC RS n: VMI (n-1)/48 in
        // RS is the VERTICAL index and US the horizontal (630 SPI § 3; ECS/
        // API § 3.4) — POM2 had them swapped. [B] Diablo 90440-00A API
        // manual p. 3-8 (text layer): "VMI is 0 … When VMI = 0, no paper
        // movement occurs" — n = 1 is legal and obeyed (it used to be
        // refused; nothing here divides by the VMI). NUL is not a parameter
        // (§ 3.9.4.1, p. 3-19): n = 0 is ignored.
        if (p0 >= 1) lineSpacing_ = static_cast<double>(p0 - 1) / 48.0;
        break;
    case 0x09: {                                   // ESC HT n
        // (n-1) HMI from the paper's position 0, not from the left margin.
        const double cell = (hmi_ > 0.0) ? hmi_ : 1.0 / actcpi_;
        curX_ = std::min(kHomeX + static_cast<double>(p0 > 0 ? p0 - 1 : 0) * cell,
                         rightMargin_);
        break;
    }
    case 0x0B: {                                   // ESC VT n
        // (n-1) VMI from the top of the PAGE, not the top margin.
        const double y = static_cast<double>(p0 > 0 ? p0 - 1 : 0) * lineSpacing_;
        curY_ = std::min(y, bottomMargin_);
        syncPaper(false);
        break;
    }
    case 0x0C: {                                   // ESC FF n: n lines per page (66 at reset)
        // A page with no room for one line is refused, as ESC H and ESC N
        // refuse theirs (PRN-4): every LF would eject, and each blank sheet
        // lands in the durable print history. [B] Diablo 630 SPI Interface
        // manual 90449-01A (Nov 81) § 3.6.4.3 (OCR, bitsavers pdf/diablo/
        // printer/630/): "Lines per page is automatically set at 66 when the
        // unit is initialized ... The minimum number of lines per page is 1;
        // the maximum number is 126" — a range; what the 630 does with a
        // value outside it is not given, and POM2 does not cap at 126. The
        // refusal of a page with no room for a line is POM2's policy.
        const double bottom = std::min(pageHeightIn_, p0 * lineSpacing_);
        if (p0 > 0 && pageHoldsALine(topMargin_, bottom)) bottomMargin_ = bottom;
        break;
    }
    case 0x0D:                                     // ESC CR P — Remote RESET
    case 0x1A:                                     // ESC SUB I — Initialize
        // § 3.23.1: ESC SUB I "will cause the Model 630 to unconditionally
        // execute an initialize sequence regardless of any error conditions
        // that may exist within the printer. This command is executed
        // immediately when received over the interface, unlike the
        // corresponding remote reset sequence ESC CR P which is queued along
        // with other commands. The Model 630 will default to the same
        // conditions that exist at power-up." [B] § 3.21.2 p. 3-25 (Rev A,
        // 12/82, page image) lists them: "Vertical Position cleared to 0
        // (paper does not move)". And § 3.9.4: ESC CR P "may also
        // be used here to cancel all optional format factors and return to
        // the format selected by the SPACING switch."
        //
        // POM2's input stream IS the queue, so the immediate/queued
        // distinction has no analogue and the two land on the same power-up
        // path, paper kept, as `ESC @` on the Epson head.
        //
        // ESC SUB's other sub-commands are deliberately untouched: R resets
        // error conditions POM2 has none of, SO is a memory test, and 1 / 3
        // request a status byte back over the serial line, which this head
        // has no return path for.
        if ((diabloCmd_ == 0x0D && p0 == 'P') || (diabloCmd_ == 0x1A && p0 == 'I'))
            resetPrinter(/*keepPaper=*/true);
        break;
    default:
        break;
    }
    diabloCmd_ = 0;
}

} // namespace pom2
