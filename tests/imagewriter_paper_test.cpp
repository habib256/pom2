// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// imagewriter_paper — the paper apart from the form (ImageWriter_Paper.cpp).
// Each case quotes the page it pins:
//
//   TR  ImageWriter II Technical Reference Manual (Apple, 1985)
//   OM  ImageWriter II Owner's Manual (Apple, 1985)
//
// ESC H nnnn 0001-9999 as a FORM length (TR p. 61), ESC H 0000 ignored and no
// form length able to eject a sheet; ESC v (TR p. 69); the top of form at the
// head at power-on and unchanged at ESC c (Tables A-1, A-2); a reverse feed
// back onto the sheet above (TR p. 73); a line across a perforation lands on
// both sheets; fanfold vs cut sheets; the paper-out sensor, ESC O / ESC o,
// the held buffer and SELECT's one line (TR p. 74, OM pp. 41-42); the
// front-panel FORM FEED only while deselected (OM p. 42); ESC > costs a
// return pass (TR pp. 63-64); round dots of the 0.30 mm wire (Apple,
// Technical Procedures ImageWriter II, Basics 13).

#include "ImageWriter.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

using pom2::ImageWriter;

namespace {

std::unique_ptr<ImageWriter> fresh(int dpi = 72)
{
    return std::make_unique<ImageWriter>(dpi, ImageWriter::PaperSize::Letter);
}

void send(ImageWriter& iw, const std::string& s)
{
    iw.printBytes(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

bool near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) < eps; }

bool rowInked(const ImageWriter::Page& p, int y0, int y1)
{
    for (int y = std::max(0, y0); y < std::min(p.h, y1); ++y)
        for (int x = 0; x < p.w; ++x)
            if (p.pix[static_cast<size_t>(y) * p.w + x]) return true;
    return false;
}

bool blank(const ImageWriter::Page& p)
{
    for (uint8_t v : p.pix) if (v) return false;
    return true;
}

const std::string kEsc = "\x1B";

// TR p. 61: "The range of nnnn is from 0001 to 9999" — one-inch mailing
// labels are its own example. Eleven labels to a Letter sheet; the sheet
// leaves only when the paper crosses its perforation.
void testLabels()
{
    auto iw = fresh();
    iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
    send(*iw, kEsc + "H0144");
    for (int k = 0; k < 10; ++k) send(*iw, "L\r\f");
    assert(iw->sheetsEjected() == 0 && "ten one-inch labels fit on one sheet");
    send(*iw, "L\r\f");                                   // the eleventh
    assert(iw->sheetsEjected() == 1 && "the FF that crosses the perforation finishes the sheet");
    const ImageWriter::Page& s = iw->completedPage(0);
    for (int k = 0; k < 11; ++k)
        assert(rowInked(s, k * 72, k * 72 + 9) && "a label at the top of every form");
    assert(near(iw->status().headY, 0.0) && "the next label's top is the new sheet's top");
}

// ESC H 0000 is outside the range: ignored. It once set a zero-length page
// and every line feed ejected a blank sheet. ESC H 0001 (the shortest form
// the TR allows) cannot do it either: sheets leave by paper length.
void testNoFormLengthEjectsTheStack()
{
    {
        auto iw = fresh();
        send(*iw, kEsc + "H0000");
        for (int k = 0; k < 3; ++k) send(*iw, "\n");
        assert(iw->sheetsEjected() == 0 && "ESC H 0000 is ignored");
        assert(near(iw->status().headY, 3.0 / 6.0));
        send(*iw, "\f");
        assert(iw->sheetsEjected() == 1 && near(iw->status().headY, 0.0) &&
               "the form is still the 11-inch sheet");
    }
    {
        auto iw = fresh();
        send(*iw, kEsc + "H0001");
        for (int k = 0; k < 200; ++k) send(*iw, "\n");     // 33.3 inches of paper
        assert(iw->sheetsEjected() <= 3 && "200 line feeds are three sheets of paper, not 200");
        const double y = iw->status().headY;
        send(*iw, "\f");
        assert(near(iw->status().headY, y + 1.0 / 144.0, 1e-3) &&
               "FF moves to the next 1/144-inch form");
    }
}

// ESC v: "Sets TOF to current position" (TR p. 69).
void testSetTopOfForm()
{
    auto iw = fresh();
    for (int k = 0; k < 12; ++k) send(*iw, "\n");          // two inches down
    send(*iw, kEsc + "v");
    send(*iw, "X\r\f");
    assert(iw->sheetsEjected() == 1);
    assert(near(iw->status().headY, 2.0) && "the next form begins two inches down the next sheet");
}

// Table A-1: at power-on "Top of form: Current position of print head";
// Table A-2: after ESC c "Top of form: Unchanged".
void testTopOfFormAtPowerOnAndEscC()
{
    {
        auto iw = fresh();
        for (int k = 0; k < 6; ++k) send(*iw, "\n");       // one inch
        iw->setPowered(false);
        iw->setPowered(true);
        send(*iw, "\f");
        assert(near(iw->status().headY, 1.0) && "power-on puts the TOF at the head");
    }
    {
        auto iw = fresh();
        for (int k = 0; k < 6; ++k) send(*iw, "\n");
        send(*iw, kEsc + "c");
        send(*iw, "\f");
        assert(near(iw->status().headY, 0.0) && "ESC c leaves the TOF where it was");
    }
}

// A form longer than the sheet (TR p. 61 allows 69 inches): the FF crosses
// one perforation and lands nine inches down the next sheet.
void testFormLongerThanSheet()
{
    auto iw = fresh();
    send(*iw, kEsc + "H2880");                            // 20 inches
    send(*iw, "A\r\f");
    assert(iw->sheetsEjected() == 1 && near(iw->status().headY, 9.0));
}

// TR p. 73: reverse line feeding works until the form's bottom edge leaves
// the tractor; POM2 keeps the sheet above attached for an inch [F]. A
// reverse feed from just below a perforation prints on the sheet above.
void testReverseFeedOntoTheSheetAbove()
{
    auto iw = fresh();
    iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
    for (int k = 0; k < 67; ++k) send(*iw, "\n");         // 1/6" into sheet 2
    assert(iw->sheetsEjected() == 0 && iw->previousSheet() && "sheet 1 still attached");
    send(*iw, kEsc + "r\n\n" + kEsc + "f");               // two lines back up
    send(*iw, "B\r");
    const ImageWriter::Page* above = iw->previousSheet();
    assert(above && rowInked(*above, 11 * 72 - 12, 11 * 72) && "B lands at the foot of sheet 1");
    assert(blank(iw->currentPage()));
    iw->formFeed();                                       // the host's tear-off
    assert(iw->sheetsEjected() == 1 && "only the printed sheet goes to the tray");

    // At the very first sheet's top, a reverse feed goes nowhere.
    auto top = fresh();
    send(*top, kEsc + "r\n\n\n");
    assert(near(top->status().headY, 0.0));
}

// A line printed across a perforation (no skip) lands on both sheets.
void testLineAcrossAPerforation()
{
    auto iw = fresh(144);
    iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
    send(*iw, kEsc + "T15");                              // 15/144-inch lines
    for (int k = 0; k < 105; ++k) send(*iw, "\n");        // 10.9375 inches
    send(*iw, "HHHH\r");
    const ImageWriter::Page* above = iw->previousSheet();
    assert(above && rowInked(*above, 11 * 144 - 9, 11 * 144) && "top of the line on sheet 1");
    assert(rowInked(iw->currentPage(), 0, 9) && "its foot on sheet 2");
}

// Fanfold vs cut sheets; the paper-out sensor (TR p. 74): "when
// approximately 7/144 inch of paper remains, the Error Light comes on and
// the printer is deselected"; OM p. 42: "After you add more paper, you can
// resume printing without losing any text. To resume printing, press the
// Select button".
void testCutSheetPaperOut()
{
    auto iw = fresh();
    iw->setSpeed(ImageWriter::Speed::Instant);
    iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
    iw->setPaperKind(ImageWriter::PaperKind::CutSheet);
    std::string job;
    for (int k = 0; k < 70; ++k) job += "LINE\r\n";
    iw->queueBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
    iw->tick(1.0);
    assert(iw->paperOut() && !iw->selected() && "the sensor stops the printer at the sheet's end");
    assert(iw->busy() && "the rest of the job waits in the printer");
    const size_t waiting = iw->pendingBytes();
    iw->tick(5.0);
    assert(iw->pendingBytes() == waiting && "nothing drains while the paper is out");

    iw->loadPaper();
    assert(!iw->paperOut() && !iw->selected() && "loading paper does not select");
    iw->setOnline(true);
    iw->tick(1.0);
    assert(!iw->busy() && "SELECT resumes the job");
    iw->formFeed();
    assert(iw->sheetsEjected() == 2 && "two cut sheets, nothing lost");
    assert(rowInked(iw->completedPage(1), 0, 72) && "the job went on at the top of the new sheet");
}

// OM p. 42: "you can press the Select button without loading more paper.
// Each time you press the Select button, one line will print."
void testSelectWithPaperOutPrintsOneLine()
{
    auto iw = fresh();
    iw->setSpeed(ImageWriter::Speed::Instant);
    iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
    iw->setPaperKind(ImageWriter::PaperKind::Fanfold, 1);   // a one-sheet stack
    std::string job;
    for (int k = 0; k < 70; ++k) job += "LINE\r\n";
    iw->queueBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
    iw->tick(1.0);
    assert(iw->paperOut());
    const size_t before = iw->pendingBytes();
    iw->setOnline(true);
    assert(iw->selected());
    iw->tick(1.0);
    assert(iw->pendingBytes() == before - 6 && "exactly one line");
    assert(!iw->selected() && iw->paperOut() && "and the printer deselects again");
}

// ESC O turns the sensor off (TR p. 74, Table 5-13): no deselect, the head
// prints on the bare platen and the ink goes nowhere.
void testSensorOff()
{
    auto iw = fresh();
    iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
    iw->setPaperKind(ImageWriter::PaperKind::CutSheet);
    send(*iw, kEsc + "O");
    for (int k = 0; k < 70; ++k) send(*iw, "LINE\r\n");
    assert(!iw->paperOut() && iw->selected() && iw->noPaper());
    assert(iw->sheetsEjected() == 1 && blank(iw->currentPage()));
    send(*iw, kEsc + "c");
    assert(iw->paperSensor() && "ESC c turns it back on (Table A-2)");
}

// OM p. 42: "Only the On/Off button works when the Select light is on."
void testFormFeedButton()
{
    auto iw = fresh();
    iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
    send(*iw, "A\r\n");
    assert(!iw->pressFormFeed() && near(iw->status().headY, 1.0 / 6.0) &&
           "selected, FORM FEED does nothing");
    iw->setOnline(false);
    assert(iw->pressFormFeed() && iw->sheetsEjected() == 1 && near(iw->status().headY, 0.0) &&
           "deselected, it feeds to the next top of form");
}

// TR pp. 63-64, Table 5-5: ESC > prints in one direction — the head comes
// back without printing, so a full line costs a return pass.
double secondsForLine(bool unidirectional)
{
    auto iw = fresh();
    iw->setSpeed(ImageWriter::Speed::Draft);
    std::string job = kEsc + "N" + (unidirectional ? kEsc + ">" : kEsc + "<");
    job += std::string(70, 'M') + "\r";
    iw->queueBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
    double t = 0.0;
    while (iw->busy() && t < 10.0) { iw->tick(0.001); t += 0.001; }
    return t;
}

void testUnidirectionalCostsAReturnPass()
{
    const double bi = secondsForLine(false);
    const double uni = secondsForLine(true);
    // 7 inches at the draft carriage (25 in/s) is 0.28 s.
    assert(uni - bi > 0.2 && uni - bi < 0.35);
}

// Round dots ([B] Apple Technical Procedures ImageWriter II, Basics 13: the
// wire is 0.30 mm). Every expectation follows from that disc on the page
// raster: ink = intensity / 31 per pixel, summed.
double inkArea(const ImageWriter::Page& p)
{
    double a = 0.0;
    for (uint8_t v : p.pix) a += (v & 0x1F) / 31.0;
    return a;
}

void testRoundDots()
{
    const double kPi = 3.14159265358979;
    // One dot alone: its ink is the disc's area, pi r^2 in page pixels —
    // 9.86 px^2 at 300 dpi (r = 1.77 px), 2.27 at 144 (r = 0.85). The
    // one-pixel anti-aliasing ramp is exact for a straight edge and a little
    // generous on a disc this small: 10 % at 300 dpi, 25 % at 144.
    for (int dpi : { 300, 144 }) {
        auto iw = fresh(dpi);
        send(*iw, kEsc + "G0001" + std::string(1, '\x01'));
        const double r = 0.5 * 0.30 / 25.4 * dpi;
        const double want = kPi * r * r, got = inkArea(iw->currentPage());
        assert(std::fabs(got - want) <= (dpi == 300 ? 0.10 : 0.25) * want && "a dot is a 0.30 mm disc");
    }
    // A full 144 x 144 block (two passes 1/144 in apart, 144 columns an
    // inch): the dots are 0.30 mm on a 0.18 mm grid, they overlap both ways,
    // so the inside is solid ink.
    {
        auto iw = fresh(288);
        iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
        std::string g;
        for (int pass = 0; pass < 2; ++pass) {
            g += kEsc + "p" + kEsc + "G0072" + std::string(72, '\xFF') + "\r";
            g += kEsc + "T01\n";
        }
        send(*iw, g);
        const ImageWriter::Page& p = iw->currentPage();
        const int x0 = static_cast<int>((ImageWriter::kHomeX + 0.05) * 288), x1 = x0 + 100;
        bool solid = true;
        for (int y = 6; y < 30; ++y)
            for (int x = x0; x < x1; ++x) solid = solid && (p.pix[static_cast<size_t>(y) * p.w + x] & 0x1F) == 31;
        assert(solid && "overlapping dots leave no paper");
    }
    // One pass at 72 per inch vertical: 0.30 mm dots on 0.353 mm rows leave
    // a 0.05 mm seam between them — the banding the 144-dpi double pass
    // exists to fill. At 288 dpi that seam is 0.6 px: lighter, not white.
    {
        auto iw = fresh(288);
        iw->setAutoFeedMode(ImageWriter::AutoFeed::Off);
        send(*iw, kEsc + "p" + kEsc + "G0072" + std::string(72, '\xFF') + "\r");
        const ImageWriter::Page& p = iw->currentPage();
        const int x = static_cast<int>((ImageWriter::kHomeX + 0.2) * 288);
        int lightest = 31;
        for (int y = 6; y < 26; ++y) lightest = std::min(lightest, p.pix[static_cast<size_t>(y) * p.w + x] & 0x1F);
        assert(lightest < 31 && lightest > 0 && "a seam between the rows, not a gap");
    }
    // Colour: a magenta dot over a yellow one mixes per pixel (the bands
    // OR'd, the ink summed), as the square dots did per cell.
    {
        auto y = fresh(300), m = fresh(300), both = fresh(300);
        for (auto* w : { y.get(), m.get(), both.get() }) w->setAutoFeedMode(ImageWriter::AutoFeed::Off);
        const std::string dot = kEsc + "G0001" + std::string(1, '\x01') + "\r";
        send(*y, kEsc + "K1" + dot);
        send(*m, kEsc + "K2" + dot);
        send(*both, kEsc + "K1" + dot + kEsc + "K2" + dot);
        const size_t c = [&] {
            const ImageWriter::Page& p = both->currentPage();
            size_t best = 0;
            for (size_t i = 0; i < p.pix.size(); ++i) if ((p.pix[i] & 0x1F) > (p.pix[best] & 0x1F)) best = i;
            return best;
        }();
        const uint8_t vy = y->currentPage().pix[c], vm = m->currentPage().pix[c], vb = both->currentPage().pix[c];
        assert((vb & 0xE0) == ((vy | vm) & 0xE0) && (vb & 0x1F) == std::min(31, (vy & 0x1F) + (vm & 0x1F)));
    }
    // The square look on request, and on every head with no wire diameter.
    {
        auto iw = fresh(300);
        iw->setDotShape(ImageWriter::DotShape::Square);
        send(*iw, kEsc + "G0001" + std::string(1, '\x01'));
        size_t full = 0, partial = 0;
        for (uint8_t v : iw->currentPage().pix) {
            full += (v & 0x1F) == 31;
            partial += (v & 0x1F) != 0 && (v & 0x1F) != 31;
        }
        // The 1/96 x 1/72 in cell at 300 dpi: about 3 x 4 whole pixels.
        assert(partial == 0 && full >= 9 && full <= 20 && "square: the whole cell, no ramp");
        auto fx = fresh(300);
        fx->setModel(pom2::IwModel::EpsonFX80);
        assert(fx->wireDiameterIn() == 0.0 && "no source for the FX-80's wire: square");
    }
}

} // namespace

// Round dots go a pass at a time (a glyph, a graphics byte) through a cache
// of their ink (ImageWriter_Paper.cpp, strikePass / strikeColumn): what the
// cache holds must never change the page. The same job on a fresh printer
// and on one that has already printed other glyphs, styles, colours and
// graphics (then fed to a new sheet) leaves the same bytes, at 144 and 300
// dpi; and a line running to the right edge (where a pass falls back to the
// dots one by one) still prints its last glyph.
void testRoundDotPassesAreStateless()
{
    std::string job = kEsc + "a2" + "NLQ: The quick brown fox 0123\r\n" +
                      kEsc + "a1" + "Draft: jumps over the lazy dog\r\n" +
                      kEsc + "a0" + kEsc + "!" + "Bold" + kEsc + "\"" + " " +
                      kEsc + "X" + "under" + kEsc + "Y" + " " + kEsc + "K2" + "magenta" +
                      kEsc + "K0" + "\r\n" + kEsc + "G0200";
    for (int i = 0; i < 200; ++i) job += static_cast<char>((i * 37) & 0xFF);
    job += "\r\n";
    std::string other = kEsc + "a2" + "Zyxw VUTS %&*() " + kEsc + "a0" + kEsc + "!" + "qrst" +
                        kEsc + "\"" + kEsc + "K1" + "abc" + kEsc + "K0" + "\r\n" + kEsc + "G0100";
    for (int i = 0; i < 100; ++i) other += static_cast<char>((i * 91 + 7) & 0xFF);
    other += "\r\n";
    for (int dpi : {144, 300}) {
        auto a = fresh(dpi);
        send(*a, job);
        auto b = fresh(dpi);
        send(*b, other + job + other + "\f");
        send(*b, job);
        assert(!blank(a->currentPage()));
        assert(a->currentPage().pix == b->currentPage().pix && "the pass cache changed the page");
    }
    // The right edge: 'W' after 'W' up to the margin, every one inked.
    auto e = fresh(144);
    send(*e, kEsc + "a2" + std::string(200, 'W') + "\r\n");
    const ImageWriter::Page& p = e->currentPage();
    int lastInk = -1;
    for (int y = 0; y < p.h; ++y)
        for (int x = 0; x < p.w; ++x)
            if (p.pix[static_cast<size_t>(y) * p.w + x] && x > lastInk) lastInk = x;
    assert(lastInk > p.w * 9 / 10 && "the glyphs at the right edge were dropped");
}

int main()
{
    testRoundDotPassesAreStateless();
    testRoundDots();
    testLabels();
    testNoFormLengthEjectsTheStack();
    testSetTopOfForm();
    testTopOfFormAtPowerOnAndEscC();
    testFormLongerThanSheet();
    testReverseFeedOntoTheSheetAbove();
    testLineAcrossAPerforation();
    testCutSheetPaperOut();
    testSelectWithPaperOutPrintsOneLine();
    testSensorOff();
    testFormFeedButton();
    testUnidirectionalCostsAReturnPass();
    std::printf("imagewriter_paper: OK\n");
    return 0;
}
