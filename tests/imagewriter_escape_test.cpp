// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// imagewriter_escape — escape-sequence parsing defects found by the
// 2026-10-27 bug hunt, kept out of imagewriter_smoke (at its size budget):
// high-bit ESC V count digits, and Epson SO's one-line expansion.

#include "ImageWriter.h"
#include "PrinterCard.h"
#include "PrinterFeedCursor.h"
#include "PrinterSoundSink.h"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>
#include <memory>

using pom2::ImageWriter;

// ── Epson SO is one line wide; ESC W 1 is not ────────────────────────────
// They shared one style bit: `SO "TITLE" CR LF` left the whole document
// expanded, and DC4 cancelled a persistent ESC W 1.
void testEpsonOneLineExpanded()
{
    auto cpiAfter = [](const std::vector<uint8_t>& job) {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        iw.setModel(pom2::IwModel::EpsonFX80);
        iw.queueBytes(job.data(), job.size());
        for (int i = 0; i < 2000 && iw.pendingBytes(); ++i) iw.tick(0.05);
        return iw.status().cpi;
    };
    assert(cpiAfter({ 0x0E, 'A' }) < 6.0);                        // SO: expanded
    assert(cpiAfter({ 0x0E, 'A', 0x0D, 0x0A, 'B' }) > 9.0);       // ends at the line
    assert(cpiAfter({ 0x1B, 'W', 1, 0x0D, 0x0A, 'B' }) < 6.0);    // ESC W 1 stays
    assert(cpiAfter({ 0x1B, 'W', 1, 0x14, 'B' }) < 6.0);          // DC4 leaves it
    assert(cpiAfter({ 0x0E, 'A', 0x14, 'B' }) > 9.0);             // DC4 ends SO
    std::printf("  ok: Epson SO is one line, ESC W 1 persists\n");
}

// ── ESC V's count digits are digits with bit 7 set too ──────────────────
// ESC V unmasks bit 7 when the command letter arrives (for the pattern
// byte), which also left the four count digits unmasked: Applesoft's
// high-bit "0100" read as a count of 0 and nothing printed.
void testRepeatCountAcceptsHighBitDigits()
{
    auto run = [](const std::vector<uint8_t>& job) {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        iw.queueBytes(job.data(), job.size());
        for (int i = 0; i < 2000 && (iw.pendingBytes() || iw.pendingRepeats()); ++i)
            iw.tick(0.05);
        return iw.currentPage().pix;
    };
    const auto plain = run({ 0x1B, 'V', '0', '1', '0', '0', 0xFF });
    const auto high  = run({ 0x9B, 0xD6, 0xB0, 0xB1, 0xB0, 0xB0, 0xFF });
    bool anyInk = false;
    for (uint8_t v : plain) if (v) { anyInk = true; break; }
    assert(anyInk);
    assert(high == plain && "high-bit count digits read as 0");
    std::printf("  ok: ESC V counts accept bit-7 digits\n");
}

// [B] Epson FX manual vol. 2 App. D p. 287: ESC ! is the FX's alone. The RX-80
// ignores it, parameter included, on this head as on the MX-80.
void testEscPMasterSelectIsTheFx()
{
    auto run = [](pom2::IwModel m, const std::vector<uint8_t>& job) {
        auto iw = std::make_unique<ImageWriter>(144, ImageWriter::PaperSize::Letter);
        iw->setModel(m);
        iw->printBytes(job.data(), job.size());
        return iw;
    };
    assert(run(pom2::IwModel::EpsonFX80, { 0x1B, '!', 0x20 })
               ->status().styleText.find("double-width") != std::string::npos);
    for (pom2::IwModel m : { pom2::IwModel::EpsonRX80, pom2::IwModel::EpsonMX80 }) {
        const std::string plain = run(m, {})->status().styleText;
        for (int mask = 0; mask < 256; ++mask)
            assert(run(m, { 0x1B, '!', static_cast<uint8_t>(mask) })->status().styleText == plain &&
                   "a head without ESC ! must not change style");
        // $41 is 'A': the parameter must not print.
        const auto with = run(m, { 0x1B, '!', 0x41, 'X' }), lone = run(m, { 'X' });
        assert(with->currentPage().pix == lone->currentPage().pix &&
               with->status().headX == lone->status().headX);
    }
    std::printf("  ok: ESC ! is the FX-80's alone\n");
}

// FX vol. 2 App. B: control codes and parameterised commands on the FX-80.
void testEpsonControlsAndLists()
{
    auto run = [](const std::vector<uint8_t>& job) {
        auto iw = std::make_unique<ImageWriter>(144, ImageWriter::PaperSize::Letter);
        iw->setModel(pom2::IwModel::EpsonFX80);
        iw->queueBytes(job.data(), job.size());
        for (int i = 0; i < 4000 && iw->pendingBytes(); ++i) iw->tick(0.05);
        return iw;
    };
    const double home = ImageWriter::kHomeX, cell = 0.1;   // Pica
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    // Undefined control codes print nothing and do not move the head (they
    // drew CP437 glyphs); NUL is ignored.
    assert(near(run({ 'A', 0x00, 0x1E, 0x10, 'B' })->status().headX, home + 2 * cell));
    // HT: power-on stops every 8 Pica columns from the margin.
    assert(near(run({ 'A', 0x09 })->status().headX, home + 0.8));
    // ESC D n1 n2 NUL: a list, consumed whole — its 10 used to line-feed.
    {
        auto iw = run({ 0x1B, 'D', 10, 20, 0, 0x09 });
        assert(near(iw->status().headX, home + 1.0));
        assert(near(iw->status().headY, run({})->status().headY));
    }
    // ESC ^ prints two graphics columns. The following parameters never print as text.
    {
        auto iw = run({ 0x1B, '^', 0, 2, 0, 1, 2, 3, 4, 0x1B, '?', 'K', 3,
                        0x1B, '&', 0, 'A', 'A', 0,1,2,3,4,5,6,7,8,9,10,11, 'X' });
        assert(near(iw->status().headX, home + 2.0 / 60 + cell));
    }
    // LF returns the carriage too (ESC/P C-27).
    assert(near(run({ 'A', 'B', 0x0A })->status().headX, home));
    // ESC W 0 cancels a pending one-line SO as well.
    assert(run({ 0x0E, 0x1B, 'W', 0, 'A' })->status().cpi > 9.0);
    std::printf("  ok: ESC/P control codes, tabs and lists per the FX manual\n");
}

// Diablo 630 (SPI § 3, ECS/API § 3.4): ESC US n is the HORIZONTAL index,
// ESC RS n the vertical — POM2 had them swapped — and control codes print
// nothing.
void testDiablo630()
{
    auto run = [](const std::vector<uint8_t>& job) {
        auto iw = std::make_unique<ImageWriter>(144, ImageWriter::PaperSize::Letter);
        iw->setModel(pom2::IwModel::LaserWriterDiablo);
        iw->queueBytes(job.data(), job.size());
        for (int i = 0; i < 4000 && iw->pendingBytes(); ++i) iw->tick(0.05);
        return iw;
    };
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    const double home = ImageWriter::kHomeX;
    // ESC US 13 → HMI 12/120 = 0.1": one character later the head is 0.1" on.
    assert(near(run({ 0x1B, 0x1F, 13, 'A' })->status().headX, home + 0.1));
    // ESC RS 5 → VMI 4/48 = 1/12".
    assert(near(run({ 0x1B, 0x1E, 5 })->status().lineSpacing, 1.0 / 12.0));
    // BEL / SO / DC1 print nothing and do not move the head.
    assert(near(run({ 0x1B, 0x1F, 13, 'A', 0x07, 0x0E, 0x11, 'B' })->status().headX, home + 0.2));
    // ESC HT n: (n-1) HMI from position 0.
    assert(near(run({ 0x1B, 0x1F, 13, 0x1B, 0x09, 6 })->status().headX, home + 0.5));
    std::printf("  ok: Diablo 630 RS/US, ESC HT and silent control codes\n");
}

// ── ESC S hands the HMI back, ESC X cancels the WP modes ────────────────
//
// Both come from Diablo's own `90440-00A Model 630/630ECS API Interface
// Manual, Rev A (12/82)` (fetched 2026-11-01 from bitsavers,
// pdf/diablo/printer/630):
//
//   § 3.9.4.1  "While the terminal is in remote HMI mode, the SPACING switch
//              is ignored. An ESC S sequence will return control of HMI to
//              the SPACING switch."
//   p. 3-13    "ESC P  Proportional Space ON (cleared by ESC S)"
//   § 3.24.11  "The sequence ESC X will cancel the following features: Auto
//              Underscore, Bold Overprint, Shadow Print, Program Mode,
//              Offset Selection, Auto Justify, Auto Center. Increased
//              carriage settling time and proportional space mode are not
//              cancelled by ESC X."
//
// POM2 dropped both, so a driver that tightened the HMI for one passage
// printed the whole rest of the job at that HMI, and ESC X left bold and
// underline standing.
void testDiabloEscSandX()
{
    auto run = [](const std::vector<uint8_t>& job) {
        auto iw = std::make_unique<ImageWriter>(144, ImageWriter::PaperSize::Letter);
        iw->setModel(pom2::IwModel::LaserWriterDiablo);
        iw->queueBytes(job.data(), job.size());
        for (int i = 0; i < 4000 && iw->pendingBytes(); ++i) iw->tick(0.05);
        return iw;
    };
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    const double home = ImageWriter::kHomeX;
    // The profile's own pitch, measured with no HMI ever set: the "SPACING
    // switch" position this head powers up in. The HMI the test sets below
    // is deliberately NOT equal to it — an earlier draft picked 12/120 =
    // 0.1", which is this head's own 10 cpi cell, so the assertion held
    // whether ESC S worked or not.
    const double cell = run({ 'A' })->status().headX - home;
    assert(cell > 0.0);
    // ESC US 25 sets HMI = 24/120 = 0.2", twice the cell.
    assert(!near(0.2, cell));
    // Without ESC S every character after it advances by that HMI.
    assert(near(run({ 0x1B, 0x1F, 25, 'A', 'B' })->status().headX, home + 0.4));
    // With ESC S the second character is back on the switch's pitch.
    assert(near(run({ 0x1B, 0x1F, 25, 'A', 0x1B, 'S', 'B' })->status().headX,
                home + 0.2 + cell));
    // ESC P is cleared by ESC S too (p. 3-13), so the advance after it is the
    // fixed cell again and not a proportional escapement.
    assert(near(run({ 0x1B, 'P', 0x1B, 'S', 'A' })->status().headX, home + cell));

    // ESC X cancels Auto Underscore and Bold Overprint...
    assert(run({ 0x1B, 'E', 0x1B, 'O' })->status().styleText.find("bold")
           != std::string::npos);
    const std::string afterX = run({ 0x1B, 'E', 0x1B, 'O', 0x1B, 'X' })->status().styleText;
    assert(afterX.find("bold")      == std::string::npos);
    assert(afterX.find("underline") == std::string::npos);
    // ...but NOT proportional space, which is § 3.24.11's last sentence and
    // the control that keeps a too-eager ESC X from clearing kStyleProp with
    // the rest.
    const std::string propAfterX = run({ 0x1B, 'P', 0x1B, 'X' })->status().styleText;
    assert(propAfterX.find("prop") != std::string::npos);
    std::printf("  ok: Diablo ESC S returns the HMI, ESC X spares prop space\n");
}

// ── ESC CR P and ESC SUB I really do re-initialise the head ─────────────
//
// API manual § 3.23.1: *"This command [ESC SUB I] will cause the Model 630 to
// unconditionally execute an initialize sequence regardless of any error
// conditions... This command is executed immediately when received over the
// interface, unlike the corresponding remote reset sequence ESC CR P which is
// queued along with other commands. The Model 630 will default to the same
// conditions that exist at power-up."* And § 3.9.4: *"The ESC CR P (Remote
// Reset) sequence may also be used here to cancel all optional format factors
// and return to the format selected by the SPACING switch."*
//
// POM2 consumed the parameter byte of both and did nothing with it, so a
// driver that opened its job with a remote reset — the normal way to clear
// whatever the last job left — inherited the previous job's HMI, VMI, tabs
// and styles. POM2's input stream IS the queue, so the immediate/queued
// distinction has no analogue here and both land on `resetPrinter()`, the
// same power-up path `ESC c` takes on the Epson head.
void testNecDotSpaceDigits()
{
    // An ASCII digit after ESC is ignored on the NEC (its dot spaces are the
    // binary 1-6) — with no parameter owed from the command before it, which
    // ate that many characters of the text.
    auto text = [](const std::string& job) {
        auto iw = std::make_unique<ImageWriter>(72, ImageWriter::PaperSize::Letter);
        iw->setModel(pom2::IwModel::NecPc8023A);
        std::vector<ImageWriter::GlyphRecord> g;
        iw->setGlyphTap(&g);
        iw->printBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
        std::string out;
        for (const auto& r : g) out += static_cast<char>(r.ch);
        iw->setGlyphTap(nullptr);
        return out;
    };
    assert(text("\x1B" "1ABCD") == "ABCD");
    assert(text("\x1B" "T16\x1B" "1ABCD") == "ABCD");
    assert(text("\x1B" "L005\x1B" "3ABCD") == "ABCD");
    assert(text("\x1B" "S0002\x01\x01\x1B" "3ABCDEF") == "ABCDEF");
    std::printf("  ok: NEC ESC 1-6 eats no text\n");
}

// The C. Itoh heads' vertical format unit, BS, CAN and the NEC's own ESC
// letters: sources in ImageWriter_CItoh.cpp and ImageWriter_LineBuffer.cpp.
void testCItohFormatUnitAndEdits()
{
    using M = pom2::IwModel;
    constexpr double kLine = 1.0 / 6.0;
    auto run = [](M m, const std::string& job) {
        auto iw = std::make_unique<ImageWriter>(72, ImageWriter::PaperSize::Letter);
        iw->setModel(m);
        iw->setAutoFeed(false);
        iw->printBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
        return iw;
    };
    auto line = [&](M m, const std::string& job) {
        return run(m, job)->status().headY / kLine;
    };
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };

    // The default format: channel 2 every sixth line, then the top of form.
    for (M m : { M::ImageWriterI, M::AppleDMP, M::Prowriter8510A, M::NecPc8023A }) {
        assert(near(line(m, "\x0B"), 6));
        assert(near(line(m, "\n\x0B\x0B"), 12));
        assert(near(line(m, "\x1F" "B"), 6));
        assert(near(line(m, "\x1F" "3"), 3) && "bit 4 set is a line count");
        assert(near(line(m, "\x1F" "H"), 0) && "bit 3 without bit 4: no command");
        assert(near(line(m, "\n\n\x1F" "C"), 0) && "no stop: the next top of form");
        assert(near(line(m, std::string(8, '\n') + "\x1Br\x0B"), 6) && "reverse feed");
    }
    // [B] The ImageWriter manual's own example, p. 63: a 12-line form.
    const std::string form = "\x1D" "A@@@B@D@@@J@L@@@P@C@@@@@A@\x1E";
    const M i1 = M::ImageWriterI;
    assert(run(i1, form)->currentPageBlank() && "a format is not text");
    assert(near(line(i1, form + "\x1F" "C"), 3));
    assert(near(line(i1, form + "\x1F" "B\x1F" "B"), 5));
    assert(near(line(i1, form + "\x1F" "A"), 9) && "A: the BOF or the TOF");
    assert(near(line(i1, form + "\x1F" "F"), 9) && "a tab not in the form: the BOF line");
    assert(near(line(i1, form + "\x0C"), 12) && "FF: the next form");
    assert(near(line(i1, form + std::string(10, '\n')), 12) && "a line feed skips from the BOF");
    assert(near(line(i1, form + "\x1B" "c\x1F" "E"), 8) && "ESC c keeps the tabs");
    assert(near(line(i1, form + "\n\x1D" "0\x0B"), 7) && "GS 0: default, TOF here");
    // [A] The NEC's test program and its printout (PC-8023A-C User's Manual for Apple
    // Users, PDF pp. 45, 55-56): a load away from the top of a form starts it there.
    {
        std::string job = "\n\n\n\x1D" "A@";
        for (int l = 2; l <= 66; ++l)
            job += std::vector<const char*>{ "B@", "D@", "H@", "P@", "`@", "@@" }[static_cast<size_t>(l % 6)];
        job += "A@\x1E";
        double last = 3.0;   // on the sheet: the form starts at its line 3
        assert(near(line(M::NecPc8023A, job), last));
        job += "VERTICAL TABULATION\r\n";
        const auto step = [&](const std::string& tab, double lines) {
            job += tab;
            const double now = line(M::NecPc8023A, job);
            assert(near(now - last, lines));
            last = now;
            job += "X\r\n";
        };
        step("\x1F\x02", 5);
        for (char c = 3; c <= 6; ++c) step(std::string("\x1F") + c, 7);
        step("\x0B", 2);
        job += "\x1F\x01";
        assert(near(line(M::NecPc8023A, job), 3) && near(66 + 3.0 - last, 31));   // the next sheet
    }
    // [B] The 8510A and the NEC know no ImageWriter pitch, script or colour letter.
    for (M m : { M::Prowriter8510A, M::NecPc8023A }) {
        const double one = run(m, "X")->status().headX, two = run(m, "2X")->status().headX;
        for (const char* esc : { "q", "n", "e", "p", "w", "x", "g", "Z" })
            assert(near(run(m, "\x1B" + std::string(esc) + "X")->status().headX, one));
        assert(near(run(m, "\x1BK2X")->status().headX, two));
        // DEL: nothing on the 8510A (p. 43), a blank cell on the NEC ([A] its printout).
        assert(near(run(m, "\x7FX")->status().headX, m == M::Prowriter8510A ? one : two));
    }
    {   // [B] 8510A p. 49: a faulty or over-long list clears every tab.
        const M p = M::Prowriter8510A;
        const double left = run(p, "")->status().headX;
        assert(run(p, "\x1B(020.\t")->status().headX > left + 1.0);
        assert(near(run(p, "\x1B(010,02A,\t")->status().headX, run(p, "")->status().headX));
        std::string many = "\x1B(";
        for (int i = 1; i <= 34; ++i) many += "0" + std::string(i < 10 ? "0" : "") + std::to_string(i) + (i < 34 ? "," : ".");
        assert(near(run(p, many + "\t")->status().headX, left));
    }
    // A load that does not start or end with a TOF is refused, text prints on.
    assert(near(line(M::Prowriter8510A, "\x1D" "B@\x0B"), 6));
    assert(!run(M::Prowriter8510A, "\x1D" "A@@@A@X")->currentPageBlank());
    // [C] The ImageWriter II swallows a load and takes its length; its VT and
    // US 1-6 are micro-feeds.
    const M i2 = M::ImageWriterII;
    assert(run(i2, form)->currentPageBlank());
    assert(near(line(i2, form + "\x0C"), 12));
    assert(near(run(i2, "\x0B")->status().headY, 2.0 / 144.0));
    assert(near(run(i2, "\x1F\x05")->status().headY, 16.0 / 144.0));
    // [B] Apple DMP manual pp. 59, 61, 82: the same unit, no GS 0.
    const M dmp = M::AppleDMP;
    assert(run(dmp, form)->currentPageBlank());
    assert(near(line(dmp, form + "\x1F" "A"), 9) && near(line(dmp, form + "\x1F" "F"), 9));
    assert(near(line(dmp, form + "\x0C"), 12));
    std::string over = "\x1D" "A@";
    for (int i = 0; i < 79; ++i) over += "@@";
    assert(near(line(dmp, over + "A@\x1E\x0C"), 0) && "80 lines: 66 kept, one sheet");
    // [B] Apple DMP Part I p. 61. The cap counts rows even at 8 lpi.
    // Paper length stands in for the DMP's SW1-4 in POM2. Check the
    // stored height directly so a sheet crossing cannot mask a bad cap.
    for (auto paper : {ImageWriter::PaperSize::Letter, ImageWriter::PaperSize::Legal}) {
        ImageWriter iw(72, paper);
        iw.setModel(dmp);
        const std::string job = "\x1B" "B" + over + "A@\x1E";
        iw.printBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
        const int rows = paper == ImageWriter::PaperSize::Letter ? 66 : 72;
        assert(near(iw.paperView().formLength, rows / 8.0));
        assert(iw.currentPageBlank());
    }
    // [B] ImageWriter I pp. 48, 63, DMP pp. 45, 61, 8510A p. 41: a form is 66
    // lines, whatever a line is. FF after ESC B feeds 66/8 = 8.25 in.
    const std::string b = "\x1B" "B";
    for (M m : { i1, dmp, M::Prowriter8510A }) {
        assert(near(run(m, b + "\x0C")->status().headY, 8.25));
        assert(near(run(m, b + "\x0B")->status().headY, 6.0 / 8.0));
        assert(near(run(m, "\n\n\n" + b + "\x0B")->status().headY, 3.0 / 6.0 + 3.0 / 8.0) &&
               "three lines down, three to go");
        assert(near(run(m, b + "\n\n\x1B" "A\x0C")->status().headY, 2.0 / 8.0 + 64.0 / 6.0));
        assert(near(run(m, "\n\n\n" "X" + b + "\x18\x0B")->status().headY, 3.0 / 6.0 + 3.0 / 8.0) &&
               "CAN keeps the line count too");
    }
    assert(near(run(i1, form + b + "\x0C")->status().headY, 12.0 / 8.0));
    // [B] The NEC does not lose its top of form; the ImageWriter II neither.
    for (M m : { M::NecPc8023A, i2 })
        assert(near(run(m, b + "\x0C")->status().headY, 0.0) && "the next sheet");

    for (M m : { M::Prowriter8510A, M::NecPc8023A }) {
        const double two = run(m, "AB")->status().headX;
        assert(near(run(m, "AB\x08")->status().headX, two) && "BS: incremental mode only");
        assert(run(m, "\x1B[AB\x08")->status().headX < two - 0.05);
        assert(near(run(m, "\x1B[AB\x18")->status().headX, two) && "CAN ignored there");
    }
    for (M m : { i1, M::AppleDMP, M::Prowriter8510A, M::NecPc8023A }) {
        auto iw = run(m, "\x1BQAB\x18");
        assert(iw->currentPageBlank() && iw->status().cpi > 16.0 && "CAN cancels text only");
    }
    assert(run(i2, "\x1BQAB\x18")->status().cpi < 13.0);

    const std::string tab = "\x1B(020.";
    const M nec = M::NecPc8023A;
    const double home = run(nec, "")->status().headX;
    assert(run(nec, tab + "\t")->status().headX > home + 1.0);
    assert(near(run(nec, tab + "\x1B" "2\t")->status().headX, home) && "NEC ESC 2");
    for (const char* sel : { "\x1B" "a", "\x1B" "b", "\x1B" "c", "\x1B" "d" })
        assert(near(run(nec, "AB" + std::string(sel) + "C")->status().headX, home + 0.3) &&
               "NEC ESC a-d: a device number, no parameter, no reset");
    // The power-on switches, [B] ImageWriter I p. 56, Grappler+ manual p. 21,
    // NEC pp. 34-35, 8510A p. 17.
    const std::string full(100, 'x');
    for (M m : { i1, dmp, M::Prowriter8510A, nec }) assert(near(line(m, full), 1));
    assert(near(line(i2, full), 0));
    for (M m : { M::Prowriter8510A, nec })
        assert(near(run(m, "A\x13" "BC\x11")->status().headX, home + 0.1) && "DC3 heard");
    assert(near(run(dmp, "A\x13" "BC\x11")->status().headX, home + 0.3));
    assert(run(nec, "0")->currentPage().pix != run(M::Prowriter8510A, "0")->currentPage().pix);
    // [B] ImageWriter I p. 44: language 2 is American again; Danish on the II.
    const std::string two2("\x1B" "D\x02\x00", 4), sign = "[\\]";
    assert(run(i1, two2 + sign)->currentPage().pix == run(i1, sign)->currentPage().pix);
    assert(run(i2, two2 + sign)->currentPage().pix != run(i2, sign)->currentPage().pix);
    // [B] DMP p. 55: tabs count 10 to the inch in proportional pitch.
    assert(near(run(dmp, "\x1Bp\x1B(011.\t")->status().headX, home + 1.0));

    // Line feed speed, [B]: 24 lines a second on the ImageWriter II (Owner's
    // Manual p. 84), 10 on the older heads (DMP App. E p. 99).
    for (M m : { i2, i1, dmp, M::Prowriter8510A, nec }) {
        auto iw = std::make_unique<ImageWriter>(72, ImageWriter::PaperSize::Letter);
        iw->setModel(m);
        const std::string feeds(48, '\n');
        iw->queueBytes(reinterpret_cast<const uint8_t*>(feeds.data()), feeds.size());
        double t = 0.0;
        while (iw->pendingBytes() && t < 60.0) { iw->tick(0.01); t += 0.01; }
        assert(std::fabs(t - (m == i2 ? 2.0 : 4.8)) < 0.2);
    }
    std::printf("  ok: C. Itoh format unit, BS, CAN, NEC ESC 2 / a-d\n");
}

// Diablo 90440-00A § 3.9.3 p. 3-18: "During proportional space mode, the HMI
// affects only tabbing and word space size (space and backspace)"; § 3.24.7:
// ESC BS is "a 1/120\" backspace movement of the carriage".
void testDiabloProportionalAndHalfBackspace()
{
    auto headX = [](const std::string& job) {
        auto iw = std::make_unique<ImageWriter>(72, ImageWriter::PaperSize::Letter);
        iw->setModel(pom2::IwModel::LaserWriterDiablo);
        iw->printBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
        return iw->status().headX - ImageWriter::kHomeX;
    };
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    const std::string hmi = "\x1B\x1F\x19";              // 24/120 = 0.2 in
    const double i = headX("\x1BPi"), w = headX("\x1BPW");
    assert(i > 0.0 && w > i);
    assert(near(headX(hmi + "\x1BPi"), i) && near(headX(hmi + "\x1BPW"), w));
    assert(near(headX(hmi + "\x1BP "), 0.2));
    assert(near(headX(hmi + "\x1BP \b"), 0.0));
    assert(near(headX("\x1BP "), headX(" ")));            // the switch's pitch
    assert(near(headX(hmi + "A\x1B\b"), 0.2 - 1.0 / 120.0));
    assert(near(headX("\x1B\b"), 0.0));                  // never past the margin
    std::printf("  ok: Diablo proportional glyphs keep their width, ESC BS\n");
}

void testDiabloRemoteReset()
{
    auto run = [](const std::vector<uint8_t>& job) {
        auto iw = std::make_unique<ImageWriter>(144, ImageWriter::PaperSize::Letter);
        iw->setModel(pom2::IwModel::LaserWriterDiablo);
        iw->queueBytes(job.data(), job.size());
        for (int i = 0; i < 4000 && iw->pendingBytes(); ++i) iw->tick(0.05);
        return iw;
    };
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    // Measured against a head that was never disturbed, so the test never has
    // to predict where `resetPrinter()` leaves the paper.
    const double cleanX  = run({ 'B', 'C' })->status().headX;
    const double cleanLs = run({ 'B', 'C' })->status().lineSpacing;
    for (const std::vector<uint8_t>& reset :
         { std::vector<uint8_t>{ 0x1B, 0x0D, 'P' },      // ESC CR P
           std::vector<uint8_t>{ 0x1B, 0x1A, 'I' } }) {  // ESC SUB I
        // Disturb every format factor the manual names, then reset.
        std::vector<uint8_t> job = { 0x1B, 0x1F, 25,     // HMI 24/120"
                                     0x1B, 0x1E, 13,     // VMI 12/48"
                                     0x1B, 'E', 0x1B, 'O' };  // underline + bold
        job.insert(job.end(), reset.begin(), reset.end());
        job.push_back('B');
        job.push_back('C');
        const auto iw = run(job);
        assert(near(iw->status().headX, cleanX));
        assert(near(iw->status().lineSpacing, cleanLs));
        assert(iw->status().styleText == "normal");
        assert(iw->diabloTabStops() == 0);
    }
    std::printf("  ok: Diablo ESC CR P / ESC SUB I re-initialise the head\n");
}


/// The five divergences the 2026-11-01 ImageWriter parity slice found against
/// the ImageWriter II Technical Reference. POM2 inherited all five from the
/// GSport / greg-kennedy reference, and web-a2e shares most of them: three
/// emulators against the manual.
/// `docs/audits/parite-imagewriter-2026-11-01.md`.
void testImageWriterManualDefaults()
{
    auto run = [](const std::vector<uint8_t>& job) {
        auto iw = std::make_unique<ImageWriter>(144, ImageWriter::PaperSize::Letter);
        iw->queueBytes(job.data(), job.size());
        for (int i = 0; i < 8000 && iw->pendingBytes(); ++i) iw->tick(0.05);
        return iw;
    };
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-4; };
    const double home = ImageWriter::kHomeX;

    // [B] TR p. 39 and Tables A-1 / A-2: "Font: Draft" at power-up.
    assert(run({})->quality() == ImageWriter::Quality::Draft &&
           "the printer powers up on the draft font");

    // [B] TR Table 4-1 p. 39: ESC m = ESC a 0, ESC M = ESC a 2 (Apple Scribe
    // compatibility). Both were swallowed as a "typeface variant".
    assert(run({ 0x1B, 'm' })->quality() == ImageWriter::Quality::Correspondence);
    assert(run({ 0x1B, 'M' })->quality() == ImageWriter::Quality::NLQ);

    // [B] TR Table 5-14 p. 75: CR insertion before LF is ON by default, so a
    // bare LF returns the carriage; ESC l 1 turns it off and the text
    // staircases, which is what POM2 always did.
    assert(near(run({ 'A', 'B', 'C', 0x0A })->status().headX, home) &&
           "a bare LF returns the carriage (CR insertion is the default)");
    {
        auto iw = run({ 0x1B, 'l', 1, 'A', 'B', 'C', 0x0A });
        assert(iw->status().headX > home + 0.2 &&
               "ESC l 1 turns the insertion off: the head stays put");
    }

    // [B] TR pp. 34 / 79 / 83: a full line overprints by default; A-6, set by
    // ESC D SP NUL, is what adds the line feed. 100 characters at the
    // power-up pitch overflow the line.
    {
        const std::vector<uint8_t> many(100, 'X');
        auto plain = run(many);
        std::vector<uint8_t> withA6 = { 0x1B, 'D', ' ', 0 };
        withA6.insert(withA6.end(), many.begin(), many.end());
        auto fed = run(withA6);
        assert(near(plain->status().headY, run({})->status().headY) &&
               "a full line overprints: no feed without A-6");
        assert(fed->status().headY > plain->status().headY &&
               "ESC D SP NUL (A-6) restores the automatic line feed");
    }

    // [B] TR p. 60: margins are counted at 9 positions/inch in pica
    // proportional and 10 in elite proportional, not at cpi_'s 10 and 12.
    // A CR parks the head on the left margin, so it reads the margin back.
    {
        auto iw = run({ 0x1B, 'p', 0x1B, 'L', '0', '0', '9', 0x0D });
        assert(near(iw->status().headX, home + 9.0 / 9.0) &&
               "pica proportional counts margin columns at 9 to the inch");
    }
    {
        auto iw = run({ 0x1B, 'P', 0x1B, 'L', '0', '1', '0', 0x0D });
        assert(near(iw->status().headX, home + 10.0 / 10.0) &&
               "elite proportional counts them at 10 to the inch");
    }
    // Control: a FIXED pitch still counts at cpi_.
    {
        auto iw = run({ 0x1B, 'E', 0x1B, 'L', '0', '1', '2', 0x0D });
        assert(near(iw->status().headX, home + 12.0 / 12.0) &&
               "fixed elite is unchanged: 12 columns to the inch");
    }
    std::printf("  ok: ImageWriter power-on defaults follow the TR, not the reference\n");
}

// Bug hunt 2026-11-01 round 3. PRN-3: ESC D NUL cancels every horizontal
// stop (ESC/P C-43: HT is then ignored); an empty list used to mean "the
// power-on stops", so HT still jumped 8 columns. A margin command restores
// the defaults (FX-80 p. 121). PRN-4: a Diablo page with no room for one line
// (ESC L at home, ESC FF 1) ejected a blank sheet on every LF, into the
// durable print history; refused now, as ESC H and ESC N refuse theirs.
void testTabCancelAndPageFloor()
{
    auto run = [](pom2::IwModel model, const std::vector<uint8_t>& job) {
        auto iw = std::make_unique<ImageWriter>(144, ImageWriter::PaperSize::Letter);
        iw->setModel(model);
        iw->queueBytes(job.data(), job.size());
        for (int i = 0; i < 8000 && iw->pendingBytes(); ++i) iw->tick(0.05);
        return iw;
    };
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    const double home = ImageWriter::kHomeX;
    const auto fx = pom2::IwModel::EpsonFX80;
    assert(near(run(fx, { 0x1B, 'D', 0, 'A', 0x09 })->status().headX, home + 0.1) &&
           "ESC D NUL: no stop is set, HT is ignored");
    assert(near(run(fx, { 0x1B, 'D', 0, 0x1B, 'l', 0, 'A', 0x09 })->status().headX,
                home + 0.8) && "a margin command restores the power-on stops");

    const auto diablo = pom2::IwModel::LaserWriterDiablo;
    assert(run(diablo, { 0x1B, 'L', 0x0A, 0x0A, 0x0A })->completedPageCount() == 0 &&
           "ESC L at home left no line: every LF ejected a sheet");
    assert(run(diablo, { 0x1B, 0x0C, 1, 0x0A, 0x0A, 0x0A })->completedPageCount() == 0 &&
           "ESC FF 1 left no line: every LF ejected a sheet");
    // Control: a bottom margin that holds lines still ends the page there.
    {
        std::vector<uint8_t> job(10, 0x0A);
        job.insert(job.end(), { 0x1B, 'L', 0x0A, 0x0A });
        assert(run(diablo, job)->completedPageCount() == 1 &&
               "ESC L below the top still ends the page at that line");
    }
    std::printf("  ok: ESC D NUL cancels tabs; a page must hold one line\n");
}

// Data streams the parser swallows whole cost no mechanism time: a custom
// font download's $0C columns, an ESC/P tab list (bug hunt 2026-11-07). Each
// $0C used to be charged a form-feed slew, holding a Grappler+'s BUSY.
void testSwallowedDataCostsNothing()
{
    auto drain = [](pom2::IwModel m, std::vector<uint8_t> b) {
        ImageWriter iw(72);
        iw.setModel(m);
        iw.setSpeed(ImageWriter::Speed::Draft);
        iw.queueBytes(b.data(), b.size());
        double t = 0.0;
        while (iw.busy() && t < 20.0) { iw.tick(0.001); t += 0.001; }
        return t;
    };
    assert(drain(pom2::IwModel::ImageWriterII,
                 { 0x1B, '-', 0x1B, 'I', 'A', 'E', 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x04, 'X' }) < 0.5 &&
           "custom-font columns were charged form feeds");
    assert(drain(pom2::IwModel::EpsonFX80, { 0x1B, 'B', 12, 0, 'X' }) < 0.5 &&
           "an ESC B list byte was charged a form feed");
    std::printf("  ok: swallowed data streams cost no mechanism time\n");
}

// The Epson and Diablo resets, pitches and MX heads against their manuals:
// page numbers beside the code, ImageWriter_EscP.cpp and _Diablo.cpp.
void testEpsonAgainstTheManuals()
{
    using M = pom2::IwModel;
    using Bytes = std::vector<uint8_t>;
    auto run = [](M m, const Bytes& job) {
        auto iw = std::make_unique<ImageWriter>(72, ImageWriter::PaperSize::Letter);
        iw->setModel(m);
        iw->setSpeed(ImageWriter::Speed::Instant);
        iw->printBytes(job.data(), job.size());
        return iw;
    };
    auto near = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    const double home = ImageWriter::kHomeX;
    constexpr uint8_t E = 0x1B, LF = 0x0A, FF = 0x0C, VT = 0x0B, SI = 0x0F;

    // A guest reset moves no paper and makes the head's line the top of form.
    for (const auto& [m, reset] : { std::pair<M, Bytes>{ M::EpsonFX80, { E, '@' } },
                                    { M::LaserWriterDiablo, { E, 0x0D, 'P' } },
                                    { M::LaserWriterDiablo, { E, 0x1A, 'I' } } }) {
        Bytes job = { 'A', LF, LF, LF };
        job.insert(job.end(), reset.begin(), reset.end());
        job.push_back('B');
        const auto iw = run(m, job);
        assert(iw->sheetsEjected() == 0 && "a guest reset ejected the sheet");
        assert(near(iw->status().headY, 0.5));
        job.push_back(FF);
        assert(run(m, job)->sheetsEjected() == 1 && near(run(m, job)->status().headY, 0.5));
    }
    // ESC C sets the top of form too: 10 lines, then a 5.5 in form from there.
    Bytes c(10, LF);
    c.insert(c.end(), { E, 'C', 33, FF });
    assert(near(run(M::EpsonFX80, c)->status().headY, 10.0 / 6.0 + 5.5));
    // ESC j goes above that top of form, and LF comes back down.
    Bytes j(10, LF);
    j.insert(j.end(), { E, 'C', 33, E, 'j', 72 });
    assert(near(run(M::EpsonFX80, j)->status().headY, 10.0 / 6.0 - 72.0 / 216.0));
    j.push_back(LF);
    assert(near(run(M::EpsonFX80, j)->status().headY, 9.0 / 6.0));

    // Elite > Proportional > Emphasized > Compressed, masked, not cancelled.
    auto cpi   = [&](const Bytes& b) { return run(M::EpsonFX80, b)->status().cpi; };
    auto style = [&](const Bytes& b) { return run(M::EpsonFX80, b)->status().styleText; };
    assert(near(cpi({ SI }), 17.16) && near(cpi({ E, 'M', SI }), 12.0));
    assert(near(cpi({ SI, E, 'M', E, 'P' }), 17.16) && "Compressed was cancelled, not masked");
    assert(near(cpi({ SI, E, 'E' }), 10.0) && near(cpi({ SI, E, 'E', E, 'F' }), 17.16));
    assert(style({ E, 'M', E, 'E' }) == "normal" && style({ E, 'M', E, 'E', E, 'P' }) == "bold");
    assert(near(cpi({ SI, E, 'p', 1 }), 10.0));

    // ESC ? reassigns a graphics letter, until a reset.
    Bytes g = { E, '?', 'K', 1, E, 'K', 60, 0 };
    g.insert(g.end(), 60, 0xFF);
    assert(near(run(M::EpsonFX80, g)->status().headX, home + 0.5));
    g.insert(g.begin() + 4, { E, '@' });
    assert(near(run(M::EpsonFX80, g)->status().headX, home + 1.0));

    // The MX heads: no Elite, VT is a line feed, the Type II's 7-bit ESC A.
    for (M m : { M::EpsonMX80, M::EpsonMX80Graftrax }) {
        assert(near(run(m, { E, 'M' })->status().cpi, 10.0));
        assert(near(run(m, { VT })->status().headY, 1.0 / 6.0));
    }
    assert(near(run(M::EpsonFX80, { VT })->status().headY, 2.0 / 6.0));
    {   // ESC N 12 leaves 54 lines on an 11-inch form ([B] Graftrax-Plus manual ch. 8), not 53.
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        iw.setModel(M::EpsonFX80);
        const uint8_t skip[] = { 0x1B, 'N', 12 }, lf = 0x0A;
        iw.printBytes(skip, 3);
        int feeds = 0;
        for (double last = -1.0; iw.status().headY > last && feeds < 100; ++feeds) {
            last = iw.status().headY;
            iw.printBytes(&lf, 1);
        }
        assert(feeds == 54);
    }
    {   // Skip off: bands of 8/72 inch cross the perforation with no gap ([B] FX vol. 1 p. 111).
        Bytes bands = { LF, LF, LF, E, 'A', 8 };
        bands.insert(bands.end(), 100, LF);
        assert(near(run(M::EpsonFX80, bands)->status().headY, 0.5 + 100.0 / 9.0 - 11.0));
        Bytes js(3, LF);
        for (int i = 0; i < 100; ++i) js.insert(js.end(), { E, 'J', 24 });
        assert(near(run(M::EpsonFX80, js)->status().headY, 0.5 + 100.0 / 9.0 - 11.0));
    }
    {   // The Type II: twelve tab stops, and none in enlarged text ([B] its manual p. 58).
        Bytes tabs = { 0x1B, 'D' };
        for (uint8_t s = 2; s <= 26; s = uint8_t(s + 2)) tabs.push_back(s);      // 13 stops
        tabs.push_back(0);
        tabs.insert(tabs.end(), 13, 0x09);
        assert(near(run(M::EpsonMX80, tabs)->status().headX, home + 2.4));
        assert(near(run(M::EpsonMX80, { 0x0E, 'A', 0x09 })->status().headX, home + 0.2));
    }
    assert(near(run(M::EpsonMX80, { E, 'B', 4, 0, VT })->status().headY, 4.0 / 6.0));
    assert(near(run(M::EpsonMX80Graftrax, { E, 'B', 4, 0, VT })->status().headY, 1.0 / 6.0));
    assert(near(run(M::EpsonMX80, { E, 'A', 134 })->status().lineSpacing, 6.0 / 72.0));
    assert(run(M::EpsonMX80, { E, 'G', E, 'W', 1 })->status().styleText == "normal");

    // A full line: the 81st character starts the next one, not the 80th; the
    // paper moves with auto LF on (MX-80 Type II p. 57).
    auto filled = [&](M m, Bytes b, int n, bool feed) {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setModel(m);
        iw.setSpeed(ImageWriter::Speed::Instant);
        iw.setAutoFeed(feed);
        b.insert(b.end(), static_cast<size_t>(n), 'X');
        iw.printBytes(b.data(), b.size());
        return iw.status();
    };
    assert(near(filled(M::EpsonFX80, {}, 80, true).headY, 0.0));
    assert(near(filled(M::EpsonFX80, {}, 81, true).headY, 1.0 / 6.0));
    assert(near(filled(M::EpsonFX80, {}, 81, true).headX, home + 0.1));
    assert(near(filled(M::EpsonFX80, {}, 81, false).headY, 0.0));
    // Exactly 80 columns, CR LF: one line, on a head that feeds when full.
    for (M m : { M::ImageWriterI, M::EpsonFX80 }) {
        Bytes line(80, 'X');
        line.insert(line.end(), { 0x0D, LF });
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setModel(m);
        iw.setSpeed(ImageWriter::Speed::Instant);
        iw.setAutoFeed(false);
        if (m == M::ImageWriterI) { const Bytes pica = { E, 'N' }; iw.printBytes(pica.data(), pica.size()); }
        iw.printBytes(line.data(), line.size());
        assert(near(iw.status().headY, 1.0 / 6.0) && "a full line and its CR LF fed twice");
    }
    // One-line expanded ends with the full line (ESC/P Reference, SO).
    assert(near(filled(M::EpsonFX80, { 0x0E }, 40, true).cpi, 5.0));
    assert(near(filled(M::EpsonFX80, { 0x0E }, 41, true).cpi, 10.0));
    // Compressed: 132 columns until ESC Q (FX vol. 2 p. 290).
    assert(near(filled(M::EpsonFX80, { SI }, 132, true).headY, 0.0));
    assert(near(filled(M::EpsonFX80, { SI }, 133, true).headY, 1.0 / 6.0));
    assert(near(filled(M::EpsonFX80, { SI, E, 'Q', 137 }, 137, true).headY, 0.0));
    // Impossible margins are ignored (FX vol. 1 pp. 117-118).
    assert(near(filled(M::EpsonFX80, { E, 'l', 10, E, 'Q', 5 }, 70, true).headY, 0.0));
    assert(near(filled(M::EpsonFX80, { E, 'l', 90 }, 1, true).headX, home + 0.1));
    // What the RX-80 and the FX-80 each lack (FX vol. 2 pp. 291, 293).
    const auto rx = M::EpsonRX80, fx = M::EpsonFX80, mxg = M::EpsonMX80Graftrax;
    assert(near(run(rx, { LF, LF, E, 'j', 36 })->status().headY, 2.0 / 6.0));
    assert(near(run(rx, { E, 'D', 20, 0, 0x09 })->status().headX, home + 0.8));
    assert(near(run(rx, { E, 'f', 1, 3 })->status().headY, 3.0 / 6.0));
    assert(near(run(fx, { E, 'f', 1, 3 })->status().headY, 0.0));
    assert(near(run(fx, { E, 'e', 0, 20, 0x09 })->status().headX, home + 0.8));
    // The Graftrax tabs are columns of the pitch in force, in any order.
    assert(near(run(mxg, { E, 'D', 10, 0, SI, 0x09 })->status().headX, home + 10 / 17.16));
    assert(near(run(mxg, { E, 'D', 20, 10, 0, 0x09 })->status().headX, home + 1.0));
    // ESC C cancels the Type II's vertical tabs (its manual p. 61).
    assert(near(run(M::EpsonMX80, { E, 'B', 5, 0, E, 'C', 66, VT })->status().headY, 1.0 / 6.0));
    // The 630's HT with no stop to the right does not move (p. 3-22).
    assert(near(run(M::LaserWriterDiablo, { 'A', 'B' })->status().headX,
                run(M::LaserWriterDiablo, { 'A', 'B', 0x09 })->status().headX));

    // The FX graphics carriage, inches a second (vol. 1 Table 11-1), and the
    // half speed of Emphasized text.
    auto seconds = [](const Bytes& b) {
        ImageWriter iw(72);
        iw.setModel(M::EpsonFX80);
        iw.setSpeed(ImageWriter::Speed::Draft);
        iw.queueBytes(b.data(), b.size());
        double t = 0.0;
        while (iw.busy() && t < 20.0) { iw.tick(0.001); t += 0.001; }
        return t;
    };
    auto pass = [&](uint8_t mode, int columns) {
        Bytes b = { E, '*', mode, static_cast<uint8_t>(columns & 255), static_cast<uint8_t>(columns >> 8) };
        b.insert(b.end(), static_cast<size_t>(columns), 0x01);
        return seconds(b);
    };
    assert(std::fabs(pass(0, 480) - 0.5) < 0.02 && std::fabs(pass(1, 960) - 1.0) < 0.02);
    assert(std::fabs(pass(2, 960) - 0.5) < 0.02 && std::fabs(pass(5, 576) - 8.0 / 12.0) < 0.02);
    // FX Series vol. 1 p. 152: a nine-wire pass takes about as long
    // as the corresponding eight-wire pass, despite twice the byte count.
    for (uint8_t mode : {0, 1}) {
        Bytes nine = {E, '^', mode, 240, 0};
        nine.insert(nine.end(), 480, 0x80);
        assert(std::fabs(seconds(nine) - pass(mode, 240)) < 0.02);
    }
    Bytes text(64, 'X'), bold = { E, 'E' };
    bold.insert(bold.end(), text.begin(), text.end());
    assert(std::fabs(seconds(text) - 0.4) < 0.02 && std::fabs(seconds(bold) - 0.8) < 0.02);
    std::printf("  ok: Epson and Diablo resets, pitches, MX heads, FX speeds\n");
}

// Scripts, Double-Strike, ESC A and ESC K's n2 on the MX, RX and FX, and the
// LaserWriter's own Diablo list: pages beside the code.
void testMxScriptsAndLaserWriterShadow()
{
    using M = pom2::IwModel;
    using Bytes = std::vector<uint8_t>;
    auto run = [](M m, const Bytes& job) {
        auto iw = std::make_unique<ImageWriter>(144, ImageWriter::PaperSize::Letter);
        iw->setModel(m);
        iw->setSpeed(ImageWriter::Speed::Instant);
        iw->printBytes(job.data(), job.size());
        return iw;
    };
    auto pix   = [&](M m, const Bytes& b) { return run(m, b)->currentPage().pix; };
    auto style = [&](M m, const Bytes& b) { return run(m, b)->status().styleText; };
    auto near  = [](double a, double b) { return std::fabs(a - b) < 1e-6; };
    constexpr uint8_t E = 0x1B;
    const M mx = M::EpsonMX80Graftrax, rx = M::EpsonRX80, fx = M::EpsonFX80;
    // [B] FX-80 manual p. 292 and Graftrax-Plus p. 7-2. The MX cannot
    // use ESC K or ESC D with the high bit forced on. [F] Ignore the opcode.
    assert(!run(mx, { E, '>', E, 'K', 1, 0 })->status().inGraphics);
    assert(run(fx, { E, '>', E, 'K', 1, 0, 1 })->status().inGraphics);
    assert(near(run(mx, { E, '>', E, 'D', 'A' })->status().headX, ImageWriter::kHomeX + 0.1));
    // ESC H ends a script on the MX alone; ESC T leaves the MX in Double-Strike.
    assert(style(mx, { E, 'S', 0, E, 'H' }) == "normal");
    assert(style(fx, { E, 'S', 0, E, 'H' }) == "superscript" && style(rx, { E, 'S', 0, E, 'H' }) == "superscript");
    assert(pix(mx, { E, 'S', 1, E, 'T', 'A' }) == pix(mx, { E, 'G', 'A' }));
    assert(pix(fx, { E, 'S', 1, E, 'T', 'A' }) == pix(fx, { 'A' }));
    // Any n but 0 is a subscript on the MX; a script always prints twice.
    assert(style(mx, { E, 'S', 2 }) == "subscript" && style(fx, { E, 'S', '0' }) == "superscript");
    assert(pix(fx, { E, 'S', 0, 'A' }) == pix(fx, { E, 'G', E, 'S', 0, 'A' }));
    // Expanded and Emphasized mask it on the MX, and give it back.
    assert(style(mx, { E, 'S', 0, E, 'W', 1 }) == "double-width");
    assert(style(mx, { E, 'S', 0, E, 'E', E, 'F' }) == "superscript");
    assert(style(fx, { E, 'S', 0, E, 'W', 1 }) == "double-width superscript");
    // n2 = $80 is 0 on the MX and RX: 60 columns, not 32828.
    Bytes g = { E, 'K', 60, 0x80 };
    g.insert(g.end(), 60, 0x01);
    g.push_back('A');
    for (M m : { mx, rx })
        assert(near(run(m, g)->status().headX, ImageWriter::kHomeX + 1.1));
    // ESC A counts from 0 again at 128 on the FX; 85/72 in is the most.
    assert(near(run(fx, { E, 'A', 140 })->status().lineSpacing, 12.0 / 72.0));
    assert(near(run(fx, { E, 'A', 100 })->status().lineSpacing, 85.0 / 72.0));
    // LaserWriter: ESC W strikes again 1/120" over and does not move the head
    // further; CR, ESC & and ESC X end it. ESC . takes no parameter.
    const M lw = M::LaserWriterDiablo;
    assert(pix(lw, { E, 'W', 'l' }) != pix(lw, { 'l' }));
    assert(near(run(lw, { E, 'W', 'l' })->status().headX, run(lw, { 'l' })->status().headX));
    assert(pix(lw, { E, 'W', 0x0D, 'l' }) == pix(lw, { 0x0D, 'l' }));
    for (uint8_t off : { '&', 'X' }) assert(pix(lw, { E, 'W', E, off, 'l' }) == pix(lw, { 'l' }));
    assert(pix(lw, { E, '.', 'A' }) == pix(lw, { 'A' }));
    std::printf("  ok: MX scripts, ESC K modulo 8, LaserWriter shadow\n");
}

// The Apple DMP against its 1983 manual, Part I: p. 34 (an unknown ESC letter
// goes with its ESC, no more), p. 45 (T00 ignored, 01 to 99), Table 4-2 and
// Appendix D (its six other languages).
void testAppleDmpManual()
{
    using M = pom2::IwModel;
    using Bytes = std::vector<uint8_t>;
    auto run = [](M m, const Bytes& job) {
        auto iw = std::make_unique<ImageWriter>(144, ImageWriter::PaperSize::Letter);
        iw->setModel(m);
        iw->setSpeed(ImageWriter::Speed::Instant);
        iw->printBytes(job.data(), job.size());
        return iw;
    };
    auto pix = [&](M m, const Bytes& b) { return run(m, b)->currentPage().pix; };
    constexpr uint8_t E = 0x1B;
    const M dmp = M::AppleDMP, i1 = M::ImageWriterI;

    for (M m : { dmp, i1 }) {
        assert(pix(m, { E, 'K', '2' }) == pix(m, { '2' }) && "no colour: the 2 prints");
        assert(pix(m, { E, 'x', 'A' }) == pix(m, { 'A' }));
        assert(run(m, { E, 'T', '0', '0' })->lineSpacing144() == 24);
        assert(run(m, { E, 'T', '0', '1' })->lineSpacing144() == 1);
    }
    assert(pix(M::ImageWriterII, { E, 'K', '0', 'A' }) == pix(M::ImageWriterII, { 'A' }));

    // Fixed letters as drawn on pp. 94-95, against the same dots sent as an
    // image: ten characters of eight dots to the inch.
    struct Letter { uint8_t lang, code, col[8]; const char* what; };
    const Letter letters[] = {
        { 3, '#', { 0, 0x48, 0x3E, 0x49, 0x49, 0x42, 0, 0 }, "British pound" },
        { 4, '[', { 0x70, 0x29, 0x24, 0x22, 0x24, 0x29, 0x70, 0 }, "German A umlaut" },
        { 1, '~', { 0, 0, 0x49, 0x7A, 0x40, 0, 0, 0 }, "Italian i grave" },
        { 5, '}', { 0, 0x20, 0x57, 0x55, 0x57, 0x38, 0x40, 0 }, "Swedish a ring" },
        { 7, 0x5C, { 0x02, 0x7D, 0x09, 0x12, 0x22, 0x7D, 0, 0 }, "Spanish N tilde" },
        { 6, 0x7C, { 0, 0x3C, 0x41, 0x42, 0x40, 0x3C, 0x40, 0 }, "French u grave" },
    };
    for (const Letter& l : letters) {
        Bytes image = { E, 'N', E, 'G', '0', '0', '0', '8' };
        image.insert(image.end(), l.col, l.col + 8);
        const bool same = pix(dmp, { E, 'N', E, 'D', l.lang, 0, l.code }) == pix(dmp, image);
        if (!same) std::printf("  wrong: %s\n", l.what);
        assert(same);
    }
    // Proportional, p. 96: the width under the drawing (£ 13, ç 10 dots of 1/144").
    const double x0 = run(dmp, { E, 'p' })->status().headX;
    assert(std::fabs(run(dmp, { E, 'p', E, 'D', 3, 0, '#' })->status().headX - x0 - 13.0 / 144) < 1e-6);
    assert(std::fabs(run(dmp, { E, 'p', E, 'D', 6, 0, 0x5C })->status().headX - x0 - 10.0 / 144) < 1e-6);
    std::printf("  ok: DMP manual: unknown ESC, T00, foreign letters\n");
}

// [B] FX-80 manual pp. 144, 148 and ESC/P Reference pp. R-67–68.
// A wire fired in the preceding column cannot fire again in modes 2/3.
// [B] FX Series vol. 1, pp. 152–154. Compare the manual's pattern
// with two separate eight-pin passes offset by exactly eight wires.
void testEpsonNinePins()
{
    using M = pom2::IwModel;
    using Bytes = std::vector<uint8_t>;
    using Shape = ImageWriter::DotShape;
    constexpr uint8_t E = 27;
    const auto home = ImageWriter::kHomeX;
    auto init = [](ImageWriter& iw, M m, Shape shape) {
        iw.setModel(m);
        iw.setAutoFeed(false);
        iw.setDotShape(shape);
        iw.setEighthDataBit(true);
        iw.setSpeed(ImageWriter::Speed::Instant);
    };
    auto print = [](ImageWriter& iw, const Bytes& data) { iw.printBytes(data.data(), data.size()); };
    for (auto shape : {Shape::Round, Shape::Square})
    for (uint8_t mode : {0, 1}) {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        init(iw, M::EpsonFX80, shape);
        print(iw, {E, '^', mode, 60, 0});
        const int dpi = mode ? 120 : 60;
        assert(iw.status().inGraphics && iw.status().graphicsDpi == dpi);
        for (int i = 0; i < 60; ++i) {
            print(iw, {uint8_t(i & 1 ? 170 : 85)});
            assert(iw.status().inGraphics);
            assert(std::fabs(iw.status().headX - home - double(i) / dpi) < 1e-6);
            print(iw, {uint8_t(i & 1 ? 128 : 0)});
        }
        assert(!iw.status().inGraphics);
        assert(std::fabs(iw.status().headX - home - 60.0 / dpi) < 1e-6);
        ImageWriter ref(144, ImageWriter::PaperSize::Letter);
        init(ref, M::EpsonFX80, shape);
        print(ref, {E, '*', mode, 60, 0});
        for (int i = 0; i < 30; ++i) print(ref, {85, 170});
        print(ref, {13, E, 'J', 24, E, '*', mode, 60, 0});
        for (int i = 0; i < 30; ++i) print(ref, {0, 128});
        assert(iw.currentPage().pix == ref.currentPage().pix);
    }
    struct Strikes final : PrinterSoundSink {
        std::vector<int> counts;
        void strike(int pins) override { counts.push_back(pins); }
        void carriageReturn(double) override {}
        void paperFeed(double) override {}
        void power(bool) override {}
    } trace;
    ImageWriter iw(144, ImageWriter::PaperSize::Letter);
    init(iw, M::EpsonFX80, Shape::Round);
    iw.setSoundSink(&trace);
    print(iw, {E, '^', 1, 0, 1});
    for (int i = 0; i < 256; ++i) print(iw, {255, uint8_t(i)});
    assert(!iw.status().inGraphics && trace.counts.size() == 256);
    for (int i = 0; i < 256; ++i) assert(trace.counts[i] == 8 + (i >= 128));
    assert(std::fabs(iw.status().headX - home - 256.0 / 120) < 1e-6);
    print(iw, {E, '^', 0, 0, 0, E, '0', 10});
    assert(std::fabs(iw.status().headY - 9.0 / 72) < 1e-6);
    print(iw, {E, '^', 0, 1, 0, 255});
    assert(iw.status().inGraphics);
    iw.resetPrinterHard();
    assert(!iw.status().inGraphics);
    ImageWriter narrow(144, ImageWriter::PaperSize::Letter);
    init(narrow, M::EpsonFX80, Shape::Square);
    // ESC ? reassigns K, not ^. Set a two-character right margin,
    // feed extra graphics containing control codes, then print text.
    print(narrow, {E, '?', 'K', 3, E, 'Q', 2, E, '^', 0, 14, 0});
    assert(narrow.status().graphicsDpi == 60);
    print(narrow, Bytes(24, 0xFF));
    const auto full = narrow.currentPage().pix;
    print(narrow, {12, 10, 13, E});
    assert(!narrow.status().inGraphics && narrow.status().headY == 0);
    assert(narrow.currentPage().pix == full);
    print(narrow, {13, 'X'});
    assert(std::fabs(narrow.status().headX - home - 0.1) < 1e-6);
    for (M m : {M::EpsonRX80, M::EpsonMX80, M::EpsonMX80Graftrax}) {
        ImageWriter other(144, ImageWriter::PaperSize::Letter);
        init(other, m, Shape::Round);
        print(other, {E, '^', 0, 2, 0, 12, 10, 13, E, 'X'});
        assert(std::fabs(other.status().headX - home - 0.1) < 1e-6);
        assert(other.status().headY == 0 && !other.status().inGraphics);
    }
}

void testEpsonConsecutiveDots()
{
    using M = pom2::IwModel;
    using Bytes = std::vector<uint8_t>;
    struct Strikes final : PrinterSoundSink {
        std::vector<int> counts;
        void strike(int pins) override { counts.push_back(pins); }
        void carriageReturn(double) override {}
        void paperFeed(double) override {}
        void power(bool) override {}
    };
    constexpr uint8_t E = 0x1B;
    const Bytes data = {0x81, 0xC1, 0xC1, 0xFF, 0xFF};
    const Bytes fired = {0x81, 0x40, 0x81, 0x7E, 0x81};
    auto print = [](M model, const Bytes& command, const Bytes& columns, int dpi, bool limited) {
        Strikes trace;
        ImageWriter iw(240, ImageWriter::PaperSize::Letter);
        iw.setModel(model);
        iw.setEighthDataBit(true);
        iw.setSpeed(ImageWriter::Speed::Instant);
        iw.setSoundSink(&trace);
        iw.printBytes(command.data(), command.size());
        for (auto c : columns) iw.printBytes(&c, 1);  // split the stream at every column
        assert(!iw.status().inGraphics);
        assert(std::fabs(iw.status().headX - ImageWriter::kHomeX - 5.0 / dpi) < 1e-6);
        const std::vector<int> expected = limited ? std::vector<int>{2,1,2,6,2}
                                                   : std::vector<int>{2,3,3,8,8};
        assert(trace.counts == expected);
        return iw.currentPage().pix;
    };
    for (auto m : {M::EpsonFX80, M::EpsonRX80}) {
        const auto slow = print(m, {E,'L',5,0}, data, 120, false);
        const auto fast = print(m, {E,'Y',5,0}, data, 120, true);
        assert(fast != slow);
        assert(fast == print(m, {E,'L',5,0}, fired, 120, true));
        assert(fast == print(m, {E,'*',2,5,0}, data, 120, true));
        assert(print(m, {E,'Z',5,0}, data, 240, true) ==
               print(m, {E,'*',3,5,0}, fired, 240, true));
        if (m == M::EpsonFX80) {
            assert(fast == print(m, {E,'?','K',2,E,'K',5,0}, data, 120, true));
            assert(slow == print(m, {E,'?','Y',1,E,'Y',5,0}, data, 120, false));
        }
    }
}

// Codes 160-254 on the Epsons: 32-126 in italics, when the card sends bit 7.
// FX Series vol. 1 (code table), vol. 2 pp. 309-313 and App. B (ESC > = #).
void testEpsonEighthBit()
{
    using M = pom2::IwModel;
    using Bytes = std::vector<uint8_t>;
    auto pix = [](M m, bool eighth, const Bytes& job) {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        iw.setModel(m);
        iw.setSpeed(ImageWriter::Speed::Instant);
        iw.setEighthDataBit(eighth);
        iw.printBytes(job.data(), job.size());
        return iw.currentPage().pix;
    };
    constexpr uint8_t E = 0x1B;
    const M fx = M::EpsonFX80, rx = M::EpsonRX80, mx = M::EpsonMX80Graftrax;
    for (M m : { fx, rx, mx }) {
        const auto italic = pix(m, false, { E, '4', 'A', E, '5', 'B' });
        assert(italic != pix(m, false, { 'A', 'B' }));
        assert(pix(m, true, { 0xC1, 'B' }) == italic && "193 is an italic A, one letter only");
        assert(pix(m, false, { 0xC1, 0xC2 }) == pix(m, false, { 'A', 'B' }) && "seven wires");
        // Control codes repeat at 128-159, so an Applesoft CR is a CR.
        assert(pix(m, true, { 'A', 0x8D, 0x8A, 'B' }) == pix(m, true, { 'A', 0x0D, 0x0A, 'B' }));
    }
    for (M m : { fx, mx }) {
        const auto italic = pix(m, false, { E, '4', 'A' }), plain = pix(m, false, { 'A' });
        assert(pix(m, false, { E, '>', 'A' }) == italic && "ESC >: the way round a 7-bit card");
        assert(pix(m, true, { E, '=', 0xC1 }) == plain);
        assert(pix(m, true, { E, '=', E, '#', 0xC1 }) == italic);
        assert(pix(m, false, { E, '>', E, '#', 'A' }) == plain);
        assert(pix(m, false, { E, '>', E, '@', 'A' }) == plain);
        // [B] ESC/P 9-pin C-211: ESC = clears the count's high bits
        // and the top pin of the graphics column. ESC # restores both.
        const auto oneDot = pix(m, true, { E, 'K', 1, 0, 0x01, 'A' });
        const auto twoDots = pix(m, true, { E, 'K', 1, 0, 0x81, 'A' });
        assert(oneDot != twoDots);
        assert(pix(m, true, { E, '=', E, 'K', 0x81, 0x80, 0x81, 'A' }) == oneDot);
        assert(pix(m, true, { E, '=', E, '#', E, 'K', 1, 0, 0x81, 'A' }) == twoDots);
    }
    // [B] FX-80 (1983) p. 77 and ESC/P 9-pin C-213. Both count bytes
    // also get bit 7, so this is a partial graphics line. Compare the
    // first column with the same two pins explicitly set.
    const auto forced = pix(fx, false, { E, '>', E, 'K', 1, 0, 1 });
    assert(forced == pix(fx, true, { E, 'K', 1, 0, 0x81 }));
    assert(forced != pix(fx, true, { E, 'K', 1, 0, 1 }));
    // The effect on an 8-bit parameter is visible independently of dots.
    auto spacing = [&](M m, uint8_t cmd, uint8_t n) {
        ImageWriter iw(144);
        iw.setModel(m);
        iw.setSpeed(ImageWriter::Speed::Instant);
        const uint8_t job[] = { E, cmd, E, '3', n };
        iw.printBytes(job, sizeof job);
        return iw.status().lineSpacing;
    };
    for (M m : { fx, mx }) {
        assert(std::fabs(spacing(m, '>', 2) - 130.0 / 216) < 1e-6);
        assert(std::fabs(spacing(m, '=', 130) - 2.0 / 216) < 1e-6);
    }
    assert(std::fabs(spacing(rx, '>', 2) - 2.0 / 216) < 1e-6);
    assert(pix(rx, false, { E, '>', 'A' }) == pix(rx, false, { 'A' }) && "not on the RX");
    for (M m : { M::ImageWriterII, M::AppleDMP })
        assert(pix(m, true, { 0xC1 }) == pix(m, true, { 'A' }));
    std::printf("  ok: Epson codes 160-254, ESC > = #\n");
}

int main()
{
    testAppleDmpManual();
    testEpsonEighthBit();
    testEpsonNinePins();
    testEpsonConsecutiveDots();
    testTabCancelAndPageFloor();
    testEpsonAgainstTheManuals();
    testMxScriptsAndLaserWriterShadow();
    testSwallowedDataCostsNothing();
    // ── The Diablo 630 tab racks are BOUNDED ─────────────────────────────
    // `ESC 1` (horizontal) and `ESC -` (vertical) cost no mechanism time, so
    // the paced drain's only brake is kCatchUpBytes — ~8192 pushes per UI
    // frame. Unbounded, and with `ESC -` re-sorting the whole vector on every
    // insert, `1B 2D` in a loop grew it without limit at O(N^2) ON THE UI
    // THREAD: the window stops painting, cancel button included. A real 630's
    // rack is one bit per column position, and POM2's two other heads bound
    // theirs at 32/16.
    {
        auto iw = std::make_unique<ImageWriter>(144, ImageWriter::PaperSize::Letter);
        iw->setModel(pom2::IwModel::LaserWriterDiablo);
        std::vector<uint8_t> job;
        for (int i = 0; i < 2000; ++i) { job.push_back(0x1B); job.push_back('-'); }
        for (int i = 0; i < 2000; ++i) { job.push_back(0x1B); job.push_back('1'); }
        iw->queueBytes(job.data(), job.size());
        for (int i = 0; i < 4000 && iw->pendingBytes(); ++i) iw->tick(0.05);
        // Both at an UNCHANGED position, so dedup alone would hold them at 1;
        // the cap is what holds them if a job really walks the page.
        assert(iw->diabloVTabStops() <= 16);
        assert(iw->diabloTabStops() <= 32);
    }
    testDiablo630();
    testImageWriterManualDefaults();
    testDiabloEscSandX();
    testNecDotSpaceDigits();
    testCItohFormatUnitAndEdits();
    testDiabloProportionalAndHalfBackspace();
    testDiabloRemoteReset();
    testEpsonControlsAndLists();
    testRepeatCountAcceptsHighBitDigits();
    testEpsonOneLineExpanded();
    testEscPMasterSelectIsTheFx();
    std::printf("imagewriter_escape: OK\n");
    return 0;
}
