// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// ImageWriter_Panel.cpp — the ImageWriter II's front panel: the buttons a
// person presses, as opposed to the commands a program sends.
//
// [B] ImageWriter II Owner's Manual (Apple, 1985) ch. 4, pp. 42-43 (OCR,
// figure on the page image): "Only the On/Off button works when the Select
// light is on. To do things like select Print Quality or issue a Form Feed,
// you must press the Select button to turn off the Select light." "By
// pressing the Print Quality button repeatedly, you can 'walk' through the
// three settings ... When only the left light is on, you get draft quality.
// When the right light is on, quality is standard. Both lights on means near
// letter quality." "Pressing the Line Feed button once and immediately
// releasing it advances the paper by one line." [B] Technical Reference p.
// 39: the font can be changed "either by pressing the Print Quality button on
// the control panel or by sending the command characters ... (the software
// commands override the setting of the control-panel button)", and Table
// 4-1's "Default: The setting of the Print Quality switch on control panel."

#include "ImageWriter.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace pom2 {

bool ImageWriter::pressPrintQuality()
{
    if (selected() || !modelProfile().qualityTiers) return false;
    // Draft → standard → NLQ → draft. [B] Sams Computerfacts "Technical
    // ImageWriter II", General Operating Instructions (OCR): "When Printer is
    // turned On, the Print Quality will be in Draft Quality mode (left LED
    // On). Pressing the Print Quality button once puts Printer in Standard
    // Quality mode (right LED On). Pressing the button again puts Printer in
    // Near Letter Quality mode (both LED's On)." [C] IW II ROM listing
    // (github.com/RealDeuce/iw2analysis @ d05862c0) $0784-$0793: the button
    // steps $AA70 by one modulo 3 (0 correspondence, 1 NLQ, 2 draft: 2 → 0 →
    // 1 → 2); $0B9F lights port A bits 7-6 from the table at $0BA2 ($40,
    // $C0, $80), so 1 = both lights = NLQ, as the Owner's Manual p. 43 says.
    switch (panelQuality_) {
    case Quality::Draft:          panelQuality_ = Quality::Correspondence; break;
    case Quality::Correspondence: panelQuality_ = Quality::NLQ;            break;
    default:                      panelQuality_ = Quality::Draft;          break;
    }
    // The button selects the font now; a later `ESC a` / `ESC m` / `ESC M`
    // overrides it until `ESC c`, which comes back to the button's (Table
    // 4-1 "Default"), and the lights show the BUTTON's (panelQuality_).
    // TWO READINGS, not settled — the code keeps the first:
    //   [B] TR p. 39 / Table 4-1 "Default: The setting of the Print Quality
    //   switch" — POM2's: `ESC c` returns to the button.
    //   [C] IW II ROM (iw2analysis @ d05862c0): ONE quality byte. `ESC a /
    //   m / M` store $AA70 and $AA71 and jump to the lights ($3121-$3129),
    //   the button steps the same $AA70 ($0784); `ESC c` ($31E3) queues a
    //   record that reaches the default setup $398F → $39DB, which stores 2
    //   (draft) and lights it (that path inferred from the dispatch chain at
    //   $1117-$1135, not traced at run time); [B] TR Table A-2 "Font:
    //   Draft". Read so, `ESC M` lights both lamps, the next press goes NLQ
    //   → draft, and `ESC c` prints draft whatever the button said.
    // Settled by: ESC c on a real ImageWriter II with the panel on NLQ, and
    // its lights after ESC M.
    quality_ = panelQuality_;
    if (sound_) sound_->printQuality(static_cast<int>(quality_));
    return true;
}

bool ImageWriter::pressLineFeed()
{
    // One press, one line. Held, [B] Owner's Manual p. 43 (read on the page
    // image): "the printer will perform repeated line feeds up to four
    // times. After the fourth line feed, the printer automatically performs
    // a form feed. When the Select light is on, pressing the Line Feed button
    // has no effect" — the panel repeats the press (ImageWriter_ImGui.cpp).
    if (selected() || !powered_) return false;
    lineFeed();
    return true;
}

// ── Power-on with a button held ─────────────────────────────────────────
//
// Self-test: [B] Owner's Manual p. 23 (page image): "press the Form Feed
// button and hold it down while you press the On/Off button ... a repeated
// printing of the ImageWriter II character set ... If you have installed the
// color ribbon, this test will print all the colors the ImageWriter II can
// generate"; [B] TR p. 21: the printout gives "the current switch positions
// ... DIPSW1(00000100) DIPSW2(1100)", and "RAM = 32KB" with the 32K option.
// [B] Apple, Technical Procedures ImageWriter II, "Basics" 1.8 (rev. May
// 91, archive.org Apple_Technical_Procedures_ImageWriter_II, page image):
// "The first part of the printout shows the ROM revision number, the DIP
// switch settings, and whether an option card is installed. Then the
// printer prints the character set continuously. (If you are using a
// colored ribbon, the printer alternates the color of each line.)" — the
// Service Source's "Self-Test" page says the same and draws identical lines.
// [C] The header's words and layout are the ROM's own strings, read in a
// uPD7810 listing of a 32 KB ImageWriter II ROM (github.com/RealDeuce/
// iw2analysis @ d05862c0, strings at 0x26D2, routine 0x222E-0x22A0, read by
// a third party and not checked against a printout): "SELF TEST",
// "ROMREV(04)", the switch line with ",'1=ON,0=OFF'", "RAM= nn KB  AT=ON|OFF",
// each indented twenty columns and followed by two line feeds. "04" is that
// dump's revision; others print theirs. [F] What is kept: no printout of a
// real self-test was found, so the 20-column indent (the analyst's reading
// of one instruction), the RAM line without an option card ("0 KB") and the
// length — half a page ("Let the ImageWriter II print a half a page or so",
// p. 61); the real test runs until the power goes off. Settled by: a
// self-test printout of a real ImageWriter II.
// THE BODY, two readings — POM2 prints 30 lines of $20-$7E (95 characters)
// each, so a line overflows a 10-cpi carriage, with `ESC K` 0-6 per line;
// the sources say a RIPPLE:
//   [B] Sams Computerfacts "Technical ImageWriter II", General Operating
//   Instructions (OCR): "then the ripple pattern will be printed
//   continuously until the test is stopped"; Line Feed stops it, Select
//   restarts it, the quality may be changed between (also Technical
//   Procedures, Basics 1.8 step 6).
//   [C] IW II ROM (iw2analysis @ d05862c0) $2358-$23A7: each line starts
//   one character later than the last ($AAAE, $7F wraps to $20), runs on
//   consecutively ($AAAD) and ends with a CR ($23A4) when the next
//   character no longer fits the line ($38D6 / CALT $00AE) — 80 characters
//   at 10 cpi; the LF comes from switch A-8, which the self-test sets
//   ($21F5-$21FB); $23AE-$23C8 opens every line with `ESC K n`, n 0..6
//   (POM2's `pass % 7` agrees).
// Kept as it is: no printout was found to check the ROM reading against.
// Settled by: a photo of a real self-test.
//
// Hex dump: [B] TR pp. 16-17: "turn the printer off, press the SELECT button,
// and hold that button down while you turn the printer back on. Then run the
// program. The data received by the printer will be printed out as
// hexadecimal codes, each pair representing a data byte. For example, the
// software reset sequence ESC c prints out as 1B63. ... To reset your
// printer to run normally, turn it off and back on." Every byte — CR, LF and
// ESC included — is two capital hex digits, no separator, lines wrapping
// where the carriage is full. [C] A lead against "no separator", LOW
// confidence: the ROM's dump routine $23C9-$243B (iw2analysis @ d05862c0,
// called from $3C95) counts four phases per input byte ($AAB3): high digit
// ($242B), low digit ($2433), a space ($2428), and a dequeue that probably
// ends in a space too — and the TR's example is OCR'd "!B63", whose
// typesetting may hide a space. Settled by: a real ImageWriter II's dump.

void ImageWriter::powerOn(PowerOnHold held)
{
    setPowered(false);
    setPowered(true);                    // a power-on: Table A-1, the switches read
    if (held == PowerOnHold::Select) {
        hexDump_ = true;
    } else if (held == PowerOnHold::FormFeed) {
        const std::vector<uint8_t> job = selfTestStream();
        queueBytes(job.data(), job.size());
    }
}

std::vector<uint8_t> ImageWriter::selfTestStream() const
{
    std::vector<uint8_t> out;
    auto add = [&](const std::string& t) { out.insert(out.end(), t.begin(), t.end()); };
    const std::string indent(20, ' ');
    add(indent + "SELF TEST\n\n");     // LF: CR insertion is on (Table A-1)
    add(indent + "ROMREV(04)\n\n");
    add(indent + dipActive_.selfTestLine() + ",'1=ON,0=OFF'\n\n");
    add(indent + "RAM= 0 KB  AT=OFF\n\n");
    const bool colour = ribbon_ == Ribbon::FourColour && modelProfile().colourRibbon;
    for (int pass = 0; pass < 30; ++pass) {
        if (colour) add(std::string("\x1BK") + static_cast<char>('0' + pass % 7));
        for (int c = 0x20; c <= 0x7E; ++c) out.push_back(static_cast<uint8_t>(c));
        add("\n");
    }
    if (colour) add("\x1BK0");
    return out;
}

void ImageWriter::hexDumpByte(uint8_t raw)
{
    // A full line of digits feeds a line (switch A-6's effect). [C] IW II
    // ROM (iw2analysis @ d05862c0) $221A-$221F: the dump mode sets switch
    // A-6 ($AA6A |= $20), and $2223 forces pica ($AA5B &= 7); the self-test
    // path sets A-8 too ($21F5-$21FB). A-6's line-full feed in the overflow
    // path ($2A78-$2AA5) is a third party's trace.
    static constexpr char kHex[] = "0123456789ABCDEF";
    const uint8_t a = switcha_;
    switcha_ = static_cast<uint8_t>(switcha_ | 0x20);   // A-6, as in ImageWriter.cpp
    printCharInternal(static_cast<uint8_t>(kHex[raw >> 4]));
    printCharInternal(static_cast<uint8_t>(kHex[raw & 0x0F]));
    switcha_ = a;
}

std::string ImageWriter::panelStatus(bool haveSource) const
{
    const CableView& cv = cableView_;
    const std::string held = " — the Apple II is waiting for the printer";
    // [B] Owner's Manual p. 41: the Error light, and TR p. 193: deselected,
    // "the DTR signal from the printer goes false", which holds a serial
    // Apple II; on a cable without the handshake the bytes are lost.
    const std::string lost = haveSource ? " — what the Apple II sends is lost" : "";
    if (!powered_)
        return "POWER is off: the printer takes nothing" + (cv.held ? held : lost);
    if (dipError())
        return "Error light: SW2-4 says an option card is fitted and none is — open "
               "that switch in Printer settings > DIP switches, then POWER off and on" +
               (cv.held ? held : lost);
    // [B] Owner's Manual p. 41: "When the Error light is on continuously, the
    // ImageWriter II has run out of paper. Load the appropriate paper and
    // press the Select button to continue printing."
    if (paperOut_)
        return std::string("Error light: out of paper — Load paper, then tick Select; "
                           "what is in the printer's buffer waits") +
               (paperGrace_ ? " (Select pressed: one more line)" : "") +
               (cv.held ? held
                        : haveSource ? std::string(" — with no handshake, what the Apple II "
                                                   "sends past the buffer is lost")
                                     : std::string());
    if (noPaper_)
        return "No paper under the head: it prints on the bare platen (ESC O turned "
               "the paper-out sensor off) — Load paper";
    if (softDeselected_)
        return "Deselected by the Apple II (DC3, switch A-5 open) — tick Select to "
               "reselect it" + (cv.held ? held : std::string(" — until then, all but DC1 is dropped"));
    if (!online_)
        return std::string("Select is off") +
               (pendingBytes() > 0 ? " — what is in the printer's buffer waits" : "") +
               (cv.held ? held : lost);
    if (cv.held)
        return "Busy: the input buffer is full — the Apple II is waiting for the printer";
    if (hexDump_)
        return "Hex dump: every byte prints as two digits until POWER is switched off";
    char buf[160];
    if (busy()) {
        const int line = lineSpacing_ != 0.0
            ? static_cast<int>(curY_ / std::abs(lineSpacing_)) + 1 : 1;
        const double left = estimatedSecondsLeft();
        if (left >= 1.0)
            std::snprintf(buf, sizeof buf, "Printing — line %d, about %.0f s left", line, left);
        else
            std::snprintf(buf, sizeof buf, "Printing — line %d", line);
        return buf;
    }
    if (continuingSheet_ && sheetInked_)
        return "A new job (ESC c) is continuing on the printed sheet on the platen — "
               "Tear off sends it to the tray";
    if (sheetInked_)
        return "A printed sheet is on the platen — Tear off sends it to the tray";
    return std::string();
}

std::string ImageWriter::panelActivity() const
{
    // Same order of precedence as panelStatus, in fewer words; what the
    // mechanism still owes said in the state's own terms (held, dropped,
    // queued), never "printing" while nothing can print.
    char owed[64] = "";
    if (pendingRepeats() > 0)
        std::snprintf(owed, sizeof owed, "%zu B + %zu repeat%s", pendingBytes(),
                      pendingRepeats(), pendingRepeats() == 1 ? "" : "s");
    else if (pendingBytes() > 0)
        std::snprintf(owed, sizeof owed, "%zu B", pendingBytes());
    const std::string q = owed;
    const bool has = !q.empty();
    if (!powered_)       return "off";
    if (dipError())      return "Error light (SW2-4)";
    if (paperOut_)       return "waiting — out of paper" + (has ? ", " + q + " held" : std::string());
    if (noPaper_)        return "no paper — printing on the platen" + (has ? ", " + q + " queued" : std::string());
    if (softDeselected_) return "deselected (DC3)" + (has ? ", dropping " + q : std::string());
    if (!online_)        return "Select off" + (has ? ", " + q + " held" : std::string());
    if (has && cableView_.held) return "printing — " + q + " queued, the Apple II waits";
    if (hexDump_)        return "hex dump" + (has ? ", " + q + " queued" : std::string());
    if (busy())          return "printing — " + q + " queued";
    if (sheetInked_)     return "sheet on the platen";
    return "ready";
}

double ImageWriter::estimatedSecondsLeft() const
{
    if (speed_ == Speed::Instant) return 0.0;
    // One printed character at the face in use, per byte still owed.
    return static_cast<double>(pendingBytes() + pendingRepeats()) * byteCost('M');
}

void ImageWriter::applyDipDefaults()
{
    // The ImageWriter II's switches (ImageWriterDip.h). The other heads keep
    // their own power-on defaults: their DIP banks are not modelled.
    if (model_ != IwModel::ImageWriterII) return;
    const ImageWriterDip& d = dipActive_;
    // Language: software switches A-1..A-3 "correspond to DIP switches 1-1,
    // 1-2, and 1-3" ([B] TR p. 34), and Tables A-1/A-2 put them "Per DIP".
    switcha_ = static_cast<uint8_t>((switcha_ & ~0x07) | d.language());
    // Perforation skip "Per SW 1-5"; B-3 OPEN is the skip (TR Table A-5).
    constexpr uint8_t kSwitchBPerforationSkip = 0x04;   // as in ImageWriter.cpp
    if (d.perfSkip()) switchb_ = static_cast<uint8_t>(switchb_ & ~kSwitchBPerforationSkip);
    // Character pitch "Per DIP switches 1-6 and 1-7" — the graphics density
    // and the ESC F unit with it, as the pitch commands set them.
    switch (d.pitch()) {
    case ImageWriterDip::Pitch::Pica:
        cpi_ = 10.0; printRes_ = 1; definedUnit_ = 80;  break;
    case ImageWriterDip::Pitch::Elite:
        cpi_ = 12.0; printRes_ = 2; definedUnit_ = 96;  break;
    case ImageWriterDip::Pitch::Ultracondensed:
        cpi_ = 17.0; printRes_ = 5; definedUnit_ = 136; break;
    case ImageWriterDip::Pitch::EliteProportional:
        cpi_ = 12.0; columnCpi_ = 10.0; printRes_ = 7; definedUnit_ = 160;
        style_ |= kStyleProp; break;
    }
    // Page length "Per DIP switch 1-4", 11 or 12 in — unless POM2's
    // stand-in has the form follow the paper (setFormFollowsPaper). It is a
    // FORM length: a 12-inch form on 11-inch paper drifts an inch a form
    // against the perforations, as it would on the printer
    // (ImageWriter_Paper.cpp).
    if (!formFollowsPaper_) {
        pageHeightIn_ = d.form12() ? 12.0 : 11.0;
        bottomMargin_ = pageHeightIn_;
    }
    serialProtocol_ = d.xonXoff() ? ImageWriterSerialLink::Protocol::XonXoff
                                  : ImageWriterSerialLink::Protocol::Hardware;
}

} // namespace pom2
