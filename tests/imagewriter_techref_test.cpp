// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// imagewriter_techref — the ImageWriter II against Apple's own documents,
// audit of 2026-12-09. Each case quotes the page it pins:
//
//   TR  ImageWriter II Technical Reference Manual (Apple, 1985)
//   OM  ImageWriter II Owner's Manual (Apple, 1985), Table C-1 p. 84
//
// What it pins: ESC D / ESC Z read their pattern bytes 8-bit (A-8, TR p. 36,
// Table 5-15); ESC c moves no paper (TR p. 87, Table A-2); ESC - leaves
// switch B-6 alone (TR pp. 36, 45, 99); the draft/NLQ face substitutions
// (TR pp. 39, 49-55); the half-height / script cell at 144 dpi (TR pp.
// 52-55); double-width and bold bit images (TR p. 107); A-7 "only CR causes
// printing" (TR p. 35, Table 6-1); the paper-feed rate (OM, TR p. 184);
// MouseText (TR Table 4-2).

#include "ImageWriter.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using pom2::ImageWriter;

namespace {

std::unique_ptr<ImageWriter> run(const std::vector<uint8_t>& job, int dpi = 144,
                                 bool cells = false)
{
    auto iw = std::make_unique<ImageWriter>(dpi, ImageWriter::PaperSize::Letter);
    // `cells`: square dots, one page pixel per wire cell — for the cases that
    // read WHERE the wires strike off the ink's bounding box. The round dot
    // (the default) spreads past its cell by design; its own geometry is
    // pinned in imagewriter_paper (testRoundDots).
    if (cells) iw->setDotShape(ImageWriter::DotShape::Square);
    iw->printBytes(job.data(), job.size());
    return iw;
}

bool near(double a, double b) { return std::fabs(a - b) < 1e-6; }

struct Box { int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1; size_t ink = 0; };

Box inkBox(const ImageWriter::Page& p)
{
    Box b;
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x)
            if (p.pix[static_cast<size_t>(y) * p.w + x]) {
                b.x0 = std::min(b.x0, x); b.x1 = std::max(b.x1, x);
                b.y0 = std::min(b.y0, y); b.y1 = std::max(b.y1, y);
                ++b.ink;
            }
    return b;
}

// [B] TR p. 36 / p. 86: "The ImageWriter II automatically changes to 8-bit
// mode when the escape-sequence command sent to it uses 8-bit data; for
// example, the software switch commands". Table 5-15: ESC D {@} CTRL-@ and
// ESC Z {@} CTRL-@ ({@} = $80) add / remove the line feed after CR.
void testSwitchBytesAreEightBit()
{
    const double line = 1.0 / 6.0;
    // ESC D $80 $00 with B-6 at its default (8th bit ignored for text).
    {
        auto iw = run({});
        iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);   // the user's SW1-8, open
        iw->printBytes(reinterpret_cast<const uint8_t*>("\x1B" "D\x80"), 3);
        iw->printChar(0x00);
        const double y0 = iw->status().headY;
        iw->printChar(0x0D);
        assert(near(iw->status().headY - y0, line) &&
               "ESC D $80 NUL must close A-8: a CR then feeds one line");
    }
    // ESC Z $80 $00 opens A-8 and overrides the DIP stand-in (On).
    {
        auto iw = run({});
        iw->setAutoFeedMode(ImageWriter::AutoFeed::On);
        iw->printBytes(reinterpret_cast<const uint8_t*>("\x1BZ\x80\x00"), 4);
        const double y0 = iw->status().headY;
        iw->printChar('A');
        iw->printChar(0x0D);
        assert(near(iw->status().headY, y0) &&
               "ESC Z $80 NUL must open A-8: a CR then only returns");
        // ESC c puts A-8 back to "Per SW 1-8" (Table A-2).
        iw->printBytes(reinterpret_cast<const uint8_t*>("\x1B" "c"), 2);
        iw->printChar(0x0D);
        assert(near(iw->status().headY - y0, line));
    }
    // TR p. 32: an Applesoft ESC D (bit 7 on every byte) closes A-8 too —
    // CHR$(27);"D";CHR$(0);CHR$(1) reaches the printer as $9B $C4 $80 $81.
    {
        auto iw = run({});
        iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
        const uint8_t hi[] = { 0x9B, 0xC4, 0x80, 0x81 };
        iw->printBytes(hi, sizeof hi);
        const double y0 = iw->status().headY;
        iw->printChar(0x8D);
        assert(near(iw->status().headY - y0, line) &&
               "Applesoft's high-bit ESC D closes A-8 (TR p. 32)");
    }
    std::printf("  ok: ESC D / ESC Z read their pattern bytes 8-bit\n");
}

// [B] TR p. 87: ESC c "prints all data in the print buffer ... and resets
// all software-controllable operating instructions as shown in ... Table
// A-2" — "Top of form: Unchanged". No paper motion; the head goes home.
void testSoftResetMovesNoPaper()
{
    auto iw = run({ 'R', 'E', 'P', 'O', 'R', 'T', 0x0D, 0x0A, 'X', 'Y' });
    const double y0 = iw->status().headY;
    iw->printBytes(reinterpret_cast<const uint8_t*>("\x1B" "c"), 2);
    assert(iw->completedPageCount() == 0 && "ESC c fed out a sheet");
    assert(!iw->currentPageBlank());
    assert(near(iw->status().headY, y0) && "ESC c moved the paper");
    assert(near(iw->status().headX, ImageWriter::kHomeX));
    std::printf("  ok: ESC c keeps the sheet and the line\n");
}

// [B] TR p. 36 / pp. 45, 99: ESC - is 8-bit for its own load; fetching a
// high-ASCII character still needs ESC Z for B-6. So a later Applesoft CR
// ($8D) is still a carriage return.
void testCustomLoadLeavesEighthBitSwitch()
{
    auto iw = run({ 0x1B, '-', 0x1B, 'I', 'A', 'E', 'Z', 'Z', 'Z', 0, 0, 0x04,
                    'Q', 'Q', 0x8D });
    assert(near(iw->status().headX, ImageWriter::kHomeX) &&
           "after ESC - a high-bit CR printed as a glyph");
    std::printf("  ok: ESC - leaves switch B-6 alone\n");
}

// [B] TR p. 39: bold, double width, half-height, scripts and proportional
// leave draft for correspondence; pp. 53-55: half-height and scripts leave
// NLQ for correspondence too.
void testFaceSubstitutions()
{
    auto page = [](std::vector<uint8_t> prefix) {
        prefix.push_back('H'); prefix.push_back('g');
        return run(prefix)->currentPage().pix;
    };
    assert(page({ 0x1B, 'a', '1', 0x1B, '!' }) == page({ 0x1B, 'a', '0', 0x1B, '!' }));
    assert(page({ 0x1B, 'a', '1', 0x0E })      == page({ 0x1B, 'a', '0', 0x0E }));
    assert(page({ 0x1B, 'a', '1', 0x1B, 'x' }) == page({ 0x1B, 'a', '0', 0x1B, 'x' }));
    assert(page({ 0x1B, 'a', '2', 0x1B, 'w' }) == page({ 0x1B, 'a', '0', 0x1B, 'w' }));
    assert(page({ 0x1B, 'a', '2', 0x1B, 'y' }) == page({ 0x1B, 'a', '0', 0x1B, 'y' }));
    // Underline alone keeps the draft face (p. 51 names no substitution).
    assert(page({ 0x1B, 'a', '1', 0x1B, 'X' }) != page({ 0x1B, 'a', '0', 0x1B, 'X' }));
    // NLQ keeps its face under bold (p. 52: "available in NLQ").
    assert(page({ 0x1B, 'a', '2', 0x1B, '!' }) != page({ 0x1B, 'a', '0', 0x1B, '!' }));
    // The guest's selection is kept: ESC W returns to draft.
    auto iw = run({ 0x1B, 'w', 0x1B, 'W' });
    assert(iw->quality() == ImageWriter::Quality::Draft);
    std::printf("  ok: draft / NLQ fall back to correspondence where the manual says\n");
}

// [B] TR pp. 52-55: half-height, sub- and superscript print correspondence
// characters at 144 dpi vertical, from wire 4 (half-height), wire 1
// (superscript) or wire 5 (subscript). A 144-dpi page: one wire = 2 px.
void testHalfHeightCell()
{
    const Box full = inkBox(run({ 0x1B, 'a', '0', 'H' }, 144, true)->currentPage());
    const Box half = inkBox(run({ 0x1B, 'w', 'H' }, 144, true)->currentPage());
    const Box sup  = inkBox(run({ 0x1B, 'x', 'H' }, 144, true)->currentPage());
    const Box sub  = inkBox(run({ 0x1B, 'y', 'H' }, 144, true)->currentPage());
    const int fullH = full.y1 - full.y0 + 1;
    assert(fullH == 14 && "a correspondence capital spans wires 1-7");
    assert(half.y1 - half.y0 + 1 == 7 && "half-height is the same capital at 1/144 in");
    assert(half.y0 == full.y0 + 6 && "half-height starts on wire 4");
    assert(half.y1 == full.y1 - 1 && "and keeps the baseline of wire 7's second pass");
    assert(sup.y0 == full.y0 && sup.y1 - sup.y0 + 1 == 7);
    assert(sub.y0 == full.y0 + 8 && sub.y1 - sub.y0 + 1 == 7);
    // Underlined half-height text uses wire 7 ([B] TR p. 53).
    const Box ul = inkBox(run({ 0x1B, 'w', 0x1B, 'X', 'H' }, 144, true)->currentPage());
    assert(ul.y1 == full.y0 + 14 && "half-height underline is on wire 7, not 9");
    std::printf("  ok: half-height / superscript / subscript at 144 dpi\n");
}

// [B] TR p. 107: "In double-width mode, the ImageWriter II prints two
// identical columns of dots for every byte of data ... In boldface mode ...
// prints each dot in the graphics pattern twice with a small shift".
void testWideAndBoldBitImage()
{
    const std::vector<uint8_t> gfx = { 0x1B, 'G', '0', '0', '0', '4', 0xFF, 0, 0xFF, 0 };
    // 288 dpi: a 96-dpi column is exactly 3 page pixels, so ink counts add up.
    auto plain = run(gfx, 288, true);
    std::vector<uint8_t> wideJob = { 0x0E };
    wideJob.insert(wideJob.end(), gfx.begin(), gfx.end());
    auto wide = run(wideJob, 288, true);
    const double pitch = 1.0 / 96.0;             // elite: 96 dpi bit image
    assert(near(plain->status().headX - ImageWriter::kHomeX, 4 * pitch));
    assert(near(wide->status().headX - ImageWriter::kHomeX, 8 * pitch) &&
           "a double-width bit image advances two columns a byte");
    assert(inkBox(wide->currentPage()).ink == 2 * inkBox(plain->currentPage()).ink);
    std::vector<uint8_t> boldJob = { 0x1B, '!' };
    boldJob.insert(boldJob.end(), gfx.begin(), gfx.end());
    assert(inkBox(run(boldJob, 288, true)->currentPage()).ink > inkBox(plain->currentPage()).ink);
    std::printf("  ok: double-width and bold bit images\n");
}

// [B] TR p. 35 / Table 6-1: with A-7 open ("Only CR causes printing", ESC Z
// @ NUL) "the LF and FF commands function only when used immediately
// following a carriage return character".
void testPrintCommandsSwitch()
{
    auto iw = run({ 0x1B, 'Z', '@', 0x00, 'A' });
    const double y0 = iw->status().headY;
    iw->printChar(0x0A);
    assert(near(iw->status().headY, y0) && "a lone LF must not act with A-7 open");
    iw->printChar(0x0C);
    assert(iw->completedPageCount() == 0);
    iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
    iw->printChar(0x0D);
    iw->printChar(0x0A);
    assert(near(iw->status().headY - y0, 1.0 / 6.0) && "CR LF still feeds");
    // Default (A-7 closed, Table A-5): a lone LF feeds.
    auto d = run({ 'A' });
    const double d0 = d->status().headY;
    d->printChar(0x0A);
    assert(near(d->status().headY - d0, 1.0 / 6.0));
    std::printf("  ok: A-7 'only CR causes printing'\n");
}

// [B] OM Table C-1 p. 84 / TR p. 184: "Line Feed Speed: Max. 24 lps @ 6 lpi"
// — 4 in/s. A form feed from the top of an 11-inch sheet is 2.75 s.
void testPaperFeedRate()
{
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);
    iw.setSpeed(ImageWriter::Speed::Draft);
    const uint8_t ff = 0x0C;
    iw.queueBytes(&ff, 1);
    int ticks = 0;
    while (iw.busy() && ticks < 600) { iw.tick(1.0 / 60.0); ++ticks; }
    const double secs = ticks / 60.0;
    assert(secs > 2.70 && secs < 2.80 && "11 in of paper at 24 lines/s of 1/6 in");
    std::printf("  ok: paper moves at 4 in/s (%.2f s for 11 in)\n", secs);
}

// [B] TR pp. 40-41, Table 4-2: MouseText is the high-ASCII $C0-$DF with the
// eighth bit included (ESC Z NUL SP), or $40-$5F after ESC &; ESC $ and
// ESC c (Table A-2) go back to standard ASCII. Glyphs: Tables C-2/C-5/C-10.
void testMouseText()
{
    auto page = [](std::vector<uint8_t> job) { return run(job)->currentPage().pix; };
    const auto plain   = page({ '@', 'A' });
    const auto mapped  = page({ 0x1B, '&', '@', 'A' });
    const auto eight   = page({ 0x1B, 'Z', 0x00, 0x20, 0xC0, 0xC1 });
    assert(mapped != plain && "ESC & must print MouseText, not @A");
    assert(mapped == eight && "ESC & @ and the 8-bit $C0 are the same glyph");
    assert(page({ 0x1B, '&', 0x1B, '$', '@', 'A' }) == plain);
    assert(page({ 0x1B, '&', 0x1B, 'c', '@', 'A' }) == plain);
    // Every tier has its own: NLQ MouseText is not the draft one.
    assert(page({ 0x1B, 'a', '2', 0x1B, '&', 'A' }) != page({ 0x1B, '&', 'A' }));
    std::printf("  ok: MouseText via ESC & and via the eighth bit\n");
}

// [B] OM Table C-1 p. 84 (and TR p. 39): draft 250, correspondence 180, NLQ
// 45 characters a second — of the face that fires — and "The printer runs at
// half speed during boldface printing" (TR p. 52). The host's Speed setting
// multiplies: 2 (the old "NLQ" choice) is x 45/250.
void testRateFollowsFace()
{
    auto secondsFor = [](std::vector<uint8_t> prefix,
                         ImageWriter::Speed speed = ImageWriter::Speed::Draft) {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setSpeed(speed);
        iw.queueBytes(prefix.data(), prefix.size());
        while (iw.busy()) iw.tick(1.0 / 6000.0);        // the prefix: free
        const std::vector<uint8_t> text(20, 'H');
        iw.queueBytes(text.data(), text.size());
        int ticks = 0;
        while (iw.busy()) { iw.tick(1.0 / 6000.0); ++ticks; }
        return ticks / 6000.0;
    };
    auto near = [](double a, double b) { return std::fabs(a - b) < 0.002; };
    assert(near(secondsFor({}), 20 / 250.0) && "draft at 250 cps");
    assert(near(secondsFor({ 0x1B, 'a', '0' }), 20 / 180.0) && "correspondence at 180");
    assert(near(secondsFor({ 0x1B, 'a', '2' }), 20 / 45.0) && "NLQ at 45");
    assert(near(secondsFor({ 0x1B, '!' }), 20 / 90.0) &&
           "bold: draft becomes correspondence, at half speed");
    assert(near(secondsFor({ 0x1B, 'a', '2', 0x1B, '!' }), 20 / 22.5));
    assert(near(secondsFor({}, ImageWriter::Speed::NLQ), 20 / 45.0) &&
           "the host's slow setting is the real rate x 45/250");
    std::printf("  ok: the print rate follows the face that fires\n");
}

// [B] Owner's Manual pp. 42-43: the Print Quality and Line Feed buttons work
// only with Select off; [B] TR p. 39: the software commands override the
// button, Table 4-1 "Default: The setting of the Print Quality switch".
void testPrintQualityButton()
{
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);
    using Q = ImageWriter::Quality;
    assert(iw.panelQuality() == Q::Draft && iw.quality() == Q::Draft);
    assert(!iw.pressPrintQuality() && "selected: the button does nothing");
    iw.setOnline(false);
    assert(iw.pressPrintQuality() && iw.quality() == Q::Correspondence);
    assert(iw.pressPrintQuality() && iw.quality() == Q::NLQ);
    const double y0 = iw.status().headY;
    assert(iw.pressLineFeed() && std::fabs(iw.status().headY - y0 - 1.0 / 6.0) < 1e-9);
    iw.setOnline(true);
    assert(!iw.pressLineFeed());
    iw.printBytes(reinterpret_cast<const uint8_t*>("\x1B" "a1"), 3);
    assert(iw.quality() == Q::Draft && "ESC a overrides the button");
    iw.printBytes(reinterpret_cast<const uint8_t*>("\x1B" "c"), 2);
    assert(iw.quality() == Q::NLQ && "ESC c comes back to the button");
    iw.resetPrinterHard();
    assert(iw.panelQuality() == Q::Draft && iw.quality() == Q::Draft &&
           "power-on: draft (TR p. 39)");
    std::printf("  ok: Print Quality / Line Feed buttons\n");
}

// [B] TR Table 2-1 pp. 22-23 / Table A-3: the DIP switches, factory "DIPSW1
// (00000100) DIPSW2(1100)" (p. 21), read at power-on (pp. 21, 24, 26).
void testDipSwitches()
{
    using pom2::ImageWriterDip;
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);
    assert(iw.activeDip().selfTestLine() == "DIPSW1(00000100) DIPSW2(1100)");
    assert(std::fabs(iw.status().cpi - 12.0) < 1e-9 && "factory: Elite");

    ImageWriterDip d;
    d.sw1 = 0x04 | 0x00;            // German (1-3 closed), Pica (1-6/1-7 open)
    d.sw2 = 0x03 | 0x04;            // 9600, XON/XOFF
    iw.setDip(d);
    assert(std::fabs(iw.status().cpi - 12.0) < 1e-9 && "not before a power-on");
    iw.setPowered(false);
    iw.setPowered(true);            // the panel's POWER reads them
    assert(std::fabs(iw.status().cpi - 10.0) < 1e-9 && "SW1-6/7 open: Pica");
    assert(iw.serialProtocol() == pom2::ImageWriterSerialLink::Protocol::XonXoff);
    // German '[' is not the American one ([B] TR Figure 2-2).
    auto bracketInk = [](const ImageWriterDip& dip) {
        ImageWriter p(144, ImageWriter::PaperSize::Letter);
        p.setDip(dip);
        p.resetPrinterHard();
        p.printChar('[');
        return p.currentPage().pix;
    };
    assert(bracketInk(d) != bracketInk(ImageWriterDip{}));
    // ESC c uses the switches as read; it does not re-read them.
    iw.setDip(ImageWriterDip{});
    iw.printBytes(reinterpret_cast<const uint8_t*>("\x1B" "c"), 2);
    assert(std::fabs(iw.status().cpi - 10.0) < 1e-9);

    // SW1-5: perforation skip from power-on — a new page starts 1/2 in down.
    {
        ImageWriterDip skip;
        skip.sw1 |= 0x10;
        ImageWriter p(72, ImageWriter::PaperSize::Letter);
        p.setDip(skip);
        p.resetPrinterHard();
        p.printBytes(reinterpret_cast<const uint8_t*>("X\x0C"), 2);
        assert(std::fabs(p.status().headY - 0.5) < 1e-9);
    }
    // SW1-4 with the form no longer following the paper: a 12-in form on
    // 14-in Legal — a FORM FEED goes 12 in down the same sheet.
    auto formLength = [](bool follow) {
        ImageWriterDip twelve;
        twelve.sw1 |= 0x08;
        ImageWriter p(72, ImageWriter::PaperSize::Legal);
        p.setDip(twelve);
        p.setFormFollowsPaper(follow);
        p.resetPrinterHard();
        p.printChar('X');
        p.printChar(0x0C);
        return p.sheetsEjected() * 14.0 + p.status().headY;
    };
    assert(std::fabs(formLength(false) - 12.0) < 1e-9 && "SW1-4: 12 in");
    assert(std::fabs(formLength(true) - 14.0) < 1e-9 && "the stand-in: Legal's 14 in");
    // SW2-4 closed with no option card: the Error light, nothing printed.
    {
        ImageWriterDip opt;
        opt.sw2 |= 0x08;
        ImageWriter p(72, ImageWriter::PaperSize::Letter);
        p.setDip(opt);
        p.resetPrinterHard();
        assert(p.dipError() && !p.selected());
        p.printChar('X');
        assert(p.currentPageBlank());
    }
    std::printf("  ok: DIP switches, read at power-on\n");
}

// [B] TR p. 84: CTRL-X "cancels all text and unexecuted commands in the next
// line of text to be printed"; p. 88 / Table 6-6: DC3 / DC1 deselect and
// select only with switch A-5 open (ESC Z DLE NUL), default deaf.
void testCancelLineAndSoftSelect()
{
    auto page = [](const std::string& job) {
        auto iw = run(std::vector<uint8_t>(job.begin(), job.end()));
        return std::make_pair(iw->currentPage().pix, iw->status().headX);
    };
    // The cancelled line leaves no ink and its ESC X never happened.
    assert(page("ABC\r\nXYZ\x1BXQ\x18" "DEF") == page("ABC\r\nDEF"));
    // An earlier line under it (CR only, overprint) survives the cancel.
    assert(page("ABC\rXYZ\x18") == page("ABC\r"));
    // A-5 closed (the default): DC3 is ignored.
    assert(page("A\x13" "B") == page("AB"));
    // A-5 open: DC3 deselects — what follows is not printed — DC1 reselects.
    const std::string open = std::string("\x1BZ\x10", 3) + std::string(1, '\0');
    auto iw = run(std::vector<uint8_t>(open.begin(), open.end()));
    iw->printBytes(reinterpret_cast<const uint8_t*>("A\x13"), 2);
    assert(iw->softDeselected() && !iw->selected());
    iw->printBytes(reinterpret_cast<const uint8_t*>("B\x11" "C"), 3);
    assert(!iw->softDeselected());
    assert(iw->currentPage().pix == page(open + "AC").first);
    std::printf("  ok: CTRL-X cancels the line; DC1 / DC3 with switch A-5\n");
}

// [B] Owner's Manual p. 23: FORM FEED held at power-on runs the self-test;
// [A] Photo of a physical ImageWriter II, Retrocomputing question 27222:
// SELECT dump prints 20 byte groups per line until the power goes off.
void testSelfTestAndHexDump()
{
    ImageWriter dump(144, ImageWriter::PaperSize::Letter);
    dump.powerOn(ImageWriter::PowerOnHold::Select);
    assert(dump.hexDump());
    dump.printBytes(reinterpret_cast<const uint8_t*>("\x1B" "c\r"), 3);
    auto plain = run({ 0x1B, 'N', '1', 'B', ' ', ' ', '6', '3', ' ', ' ', '0', 'D' });
    assert(dump.currentPage().pix == plain->currentPage().pix &&
           "ESC c CR prints three separated byte pairs");
    std::vector<ImageWriter::GlyphRecord> glyphs;
    dump.setGlyphTap(&glyphs);
    for (int i = 3; i <= 20; ++i) dump.printChar(0);
    assert(glyphs.size() == 18 * 4);
    assert(glyphs[17 * 4].y > glyphs[16 * 4].y);
    assert(near(glyphs[17 * 4].x, 0.25));
    dump.setGlyphTap(nullptr);
    dump.setPowered(false);
    dump.setPowered(true);
    assert(!dump.hexDump() && "off and on again: normal printing");

    // At every pitch the ripple stops where the printer would wrap: no row
    // goes on over its own first column.
    for (int pitch = 0; pitch < 4; ++pitch) {
        ImageWriter rip(72, ImageWriter::PaperSize::Letter);
        auto dip = rip.dip();
        dip.sw1 = static_cast<uint8_t>((dip.sw1 & ~0x60) | (pitch << 5));
        rip.setDip(dip);
        std::vector<ImageWriter::GlyphRecord> row;
        rip.setGlyphTap(&row);
        rip.powerOn(ImageWriter::PowerOnHold::FormFeed);
        rip.flushPending();
        assert(row.size() > 30 * 60);
        for (size_t i = 1; i < row.size(); ++i)
            assert((row[i].sheet != row[i - 1].sheet || row[i].y > row[i - 1].y + 1e-9 ||
                    row[i].x > row[i - 1].x) && "a self-test row wrapped");
        rip.setGlyphTap(nullptr);
    }

    ImageWriter st(72, ImageWriter::PaperSize::Letter);
    st.powerOn(ImageWriter::PowerOnHold::FormFeed);
    assert(st.pendingBytes() > 0 && "the self-test is a job of its own");
    st.flushPending();
    assert(!st.currentPageBlank());
    // Technical Procedures 1.8: ROM revision, switches, option card, then
    // the character set; the words are the ROM's (iw2analysis), the switch
    // line TR p. 21's.
    const std::string raw(st.rawStream().begin(), st.rawStream().end());
    const std::string pad(20, ' ');
    assert(raw.rfind(pad + "SELF TEST\n\n" + pad + "ROMREV(04)\n\n" + pad +
                     "DIPSW1(00000100) DIPSW2(1100),'1=ON,0=OFF'\n\n" + pad +
                     "RAM= 0 KB  AT=OFF\n\n", 0) == 0 &&
           "the header: SELF TEST, ROMREV, the switch line of TR p. 21, RAM");
    const auto body = raw.find("\x1bK0");
    assert(body != std::string::npos);
    size_t pos = body;
    for (int row = 0; row < 30; ++row) {
        assert(raw.substr(pos, 3) == std::string("\x1bK") + char('0' + row % 7));
        pos += 3;
        for (int col = 0; col < 96; ++col)
            assert(raw.at(pos++) == char(0x20 + (row + col) % 95));  // factory Elite
        assert(raw.at(pos++) == '\n');
    }
    assert(raw.substr(pos) == "\x1bK0");

    ImageWriter pica(72, ImageWriter::PaperSize::Letter);
    pica.setDip(pom2::ImageWriterDip::fromBits(0, 3));
    pica.powerOn(ImageWriter::PowerOnHold::FormFeed);
    pica.flushPending();
    const std::string picaRaw(pica.rawStream().begin(), pica.rawStream().end());
    const auto firstColour = picaRaw.find("\x1bK0");
    assert(firstColour != std::string::npos);
    assert(picaRaw.find('\n', firstColour) == firstColour + 3 + 80);
    std::printf("  ok: self-test and hex dump at power-on\n");
}

// The owner's concern behind the old ESC c eject: "a short report with no
// trailing form feed vanished the moment the next program sent its init".
// With ESC c moving no paper (TR p. 87) the report stays on the platen, the
// next job prints below it on the same sheet, and the sheet reaches the tray
// at the next form feed, at Tear off, and across a power-off.
void testShortReportIsNotLost()
{
    auto job1 = std::string("REPORT\r\n");
    auto job2 = std::string("\x1B" "cNEXT JOB\r\n");
    auto both = [&](ImageWriter& iw) {
        iw.printBytes(reinterpret_cast<const uint8_t*>(job1.data()), job1.size());
        const size_t afterOne = inkBox(iw.currentPage()).ink;
        iw.printBytes(reinterpret_cast<const uint8_t*>(job2.data()), job2.size());
        assert(iw.completedPageCount() == 0 && !iw.currentPageBlank());
        const Box b = inkBox(iw.currentPage());
        assert(b.ink > afterOne && b.y1 - b.y0 > 14 && "the next job is BELOW the report");
        return b.ink;
    };
    {   // the guest's own form feed
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        const size_t ink = both(iw);
        iw.printChar(0x0C);
        assert(iw.completedPageCount() == 1 && inkBox(iw.completedPage(0)).ink == ink);
    }
    {   // the FORM FEED button
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        const size_t ink = both(iw);
        iw.formFeed();
        assert(iw.completedPageCount() == 1 && inkBox(iw.completedPage(0)).ink == ink);
    }
    {   // POWER off and on: the sheet stays on the platen (and quit feeds it
        // out to the history: MainWindow's shutdown, bug hunt 2026-11-18)
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        const size_t ink = both(iw);
        iw.setPowered(false);
        iw.setPowered(true);
        assert(iw.completedPageCount() == 0 && inkBox(iw.currentPage()).ink == ink);
        iw.formFeed();
        assert(iw.completedPageCount() == 1);
    }
    std::printf("  ok: a report before ESC c is kept and reaches the tray\n");
}

} // namespace

// [A] Apple's print sample No. 1792842 (measured on its scan): MouseText
// under a proportional pitch advances 16 dot columns of that density.
// [B] TR p. 6: an unknown ESC letter is dropped with the ESC, a control
// byte included.
void testMouseTextProportionalAndUnknownEscape()
{
    for (const char* pitch : { "P", "p" }) {
        auto iw = run({});
        const double unit = pitch[0] == 'P' ? 160.0 : 144.0;
        const std::string job = std::string("\x1B") + pitch + "\x1B&";
        iw->printBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
        const double x0 = iw->status().headX;
        iw->printChar('@');                       // MouseText under ESC &
        assert(near(iw->status().headX - x0, 16.0 / unit) && "16 columns of the pitch");
    }
    auto iw = run({});
    const double x0 = iw->status().headX, y0 = iw->status().headY;
    iw->printBytes(reinterpret_cast<const uint8_t*>("\x1B" "j\x1B\r"), 4);
    assert(near(iw->status().headX, x0) && near(iw->status().headY, y0) &&
           iw->currentPageBlank() && "ESC j and ESC CR: both bytes ignored");
    std::printf("  ok: proportional MouseText, unknown ESC\n");
}

int main()
{
    std::printf("ImageWriter II vs the Technical Reference\n");
    testMouseTextProportionalAndUnknownEscape();
    testSwitchBytesAreEightBit();
    testSoftResetMovesNoPaper();
    testCustomLoadLeavesEighthBitSwitch();
    testFaceSubstitutions();
    testHalfHeightCell();
    testWideAndBoldBitImage();
    testPrintCommandsSwitch();
    testPaperFeedRate();
    testMouseText();
    testRateFollowsFace();
    testPrintQualityButton();
    testDipSwitches();
    testCancelLineAndSoftSelect();
    testSelfTestAndHexDump();
    testShortReportIsNotLost();
    std::printf("PASS\n");
    return 0;
}
