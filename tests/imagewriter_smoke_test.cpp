// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// ImageWriter smoke test — pins the host-side Apple ImageWriter II printer
// (src/ImageWriter.cpp, ported from greg-kennedy/ImageWriter) plus the
// spool→printer seam the UI streams through.
//
// What is pinned, and why each matters:
//
//   1. Paper geometry — page raster = paper size (points/72) x page DPI.
//      Everything downstream (dot positions, PNG export) is in those units.
//   2. Text path — a glyph lays down ink; bit 7 is stripped so Apple II
//      output ("HELLO" with the high bit set, which is what COUT emits)
//      prints the same as plain ASCII; CR parks the head at the left
//      margin; LF advances by the line spacing.
//   3. Colour ribbon — ESC K selects a band, and overprinting two bands
//      ORs them into the correct mixed colour (magenta|yellow = red).
//      This is the encoding the whole page raster is built on.
//   4. Bit-image graphics — ESC G nnnn consumes exactly nnnn bytes as
//      dot columns and puts each column's 8 pins on paper at the pitch's
//      density. Screen dumps and Print Shop output are nothing but this.
//   5. Command framing — ESC R (repeat) expands without inflating the
//      byte odometer, and an unknown ESC command swallows only itself.
//   6. Paper handling — FF ejects onto the completed stack, a blank sheet
//      is not ejected by the FORM FEED button, and the stack is capped
//      (a guest that form-feeds in a loop must not exhaust host RAM).
//   7. Spool seam — PrinterCard::drainSpoolFrom hands over exactly the
//      bytes written since the previous poll, and replays from 0 after a
//      clearSpool() so the printer never goes silently deaf.
//   8. Eject invalidation — an eject reallocates the completed-sheet
//      vector and, at the cap, renames every index. The panel's ordering
//      discipline rests on that; this is where it is stated.
//   9. Repeat pacing — ESC R / ESC V / ESC U ask for up to 9999 units of
//      work from one input byte, and the mechanism budgets only ever look
//      between input bytes. The run must be resumable, not atomic.

#include "ImageWriter.h"
#include "PrinterCard.h"
#include "PrinterFeedCursor.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

using pom2::ImageWriter;

namespace {

void feed(ImageWriter& iw, const char* s)
{
    iw.printBytes(reinterpret_cast<const uint8_t*>(s), std::strlen(s));
}

/// `feed()` measures with strlen, so it silently truncates at the first NUL —
/// and half the switch commands take CTRL-@ ($00) as a parameter (`ESC Z
/// <0><4>` is the manual's own "perforation skip enabled"). Feeding those
/// through `feed()` delivers the ESC and the letter and drops the parameters,
/// which then arrive as the first two bytes of whatever comes next.
void feedN(ImageWriter& iw, const std::string& s)
{
    iw.printBytes(reinterpret_cast<const uint8_t*>(s.data()), s.size());
}

size_t inkPixels(const ImageWriter::Page& p)
{
    size_t n = 0;
    for (uint8_t v : p.pix) if (v != 0) ++n;
    return n;
}

/// Ribbon band (top 3 bits) of the first inked pixel, or 0 if the page is
/// blank.
uint8_t firstBand(const ImageWriter::Page& p)
{
    for (uint8_t v : p.pix) if (v != 0) return static_cast<uint8_t>(v >> 5);
    return 0;
}

void testPaperGeometry()
{
    ImageWriter iw(144, ImageWriter::PaperSize::Letter);
    assert(iw.pageWidth()  == static_cast<int>(8.5 * 144));   // 1224
    assert(iw.pageHeight() == static_cast<int>(11.0 * 144));  // 1584
    assert(iw.currentPageBlank());
    assert(iw.completedPageCount() == 0);

    iw.setPaperSize(ImageWriter::PaperSize::A4);
    assert(iw.pageWidth()  == static_cast<int>(595 / 72.0 * 144));
    assert(iw.pageHeight() == static_cast<int>(842 / 72.0 * 144));

    iw.setDpi(72);
    assert(iw.dpi() == 72);
    assert(iw.pageWidth() == static_cast<int>(595 / 72.0 * 72));

    // Out-of-range DPI clamps rather than producing a degenerate raster.
    iw.setDpi(10000);
    assert(iw.dpi() == ImageWriter::kMaxDpi);

    std::printf("  ok: paper geometry (size x DPI → raster)\n");
}

void testTextAndHighBit()
{
    ImageWriter plain(144, ImageWriter::PaperSize::Letter);
    feed(plain, "HELLO");
    const size_t plainInk = inkPixels(plain.currentPage());
    assert(plainInk > 0);
    assert(firstBand(plain.currentPage()) == 7);        // black ribbon

    // Apple II COUT sets bit 7 on every character; soft switch B-6 is open
    // by default, so the printer must mask it back off.
    ImageWriter hiBit(144, ImageWriter::PaperSize::Letter);
    const uint8_t msbHello[] = { 'H'|0x80, 'E'|0x80, 'L'|0x80, 'L'|0x80, 'O'|0x80 };
    hiBit.printBytes(msbHello, sizeof(msbHello));
    assert(hiBit.currentPage().pix == plain.currentPage().pix);

    // The "LF after CR" DIP switch defaults on — the Apple II never sends
    // an LF, so with it off every printout would overprint one line.
    assert(plain.autoFeed());
    {
        ImageWriter cr(144, ImageWriter::PaperSize::Letter);
        const double before = cr.status().headY;
        feed(cr, "A\r");
        assert(cr.status().headY > before);
        cr.resetPrinterHard();
        cr.setAutoFeed(false);
        const double flat = cr.status().headY;
        feed(cr, "A\r");
        assert(cr.status().headY == flat);
    }

    // CR returns the head to the left margin, LF advances one line.
    ImageWriter iw(144, ImageWriter::PaperSize::Letter);
    iw.setAutoFeed(false);
    feed(iw, "AB");
    const double afterTwo = iw.status().headX;
    assert(afterTwo > 0.25);                            // moved right of margin
    feed(iw, "\r");
    assert(iw.status().headX == 0.25);                  // ImageWriter left margin
    const double y0 = iw.status().headY;
    feed(iw, "\n");
    const double y1 = iw.status().headY;
    assert(y1 > y0 && (y1 - y0) > 0.16 && (y1 - y0) < 0.17);   // 1/6 in

    // ESC B → 1/8 in spacing.
    feed(iw, "\x1b" "B\n");
    const double y2 = iw.status().headY;
    assert((y2 - y1) > 0.12 && (y2 - y1) < 0.13);

    std::printf("  ok: glyph ink, bit-7 strip, CR/LF, ESC A/B spacing\n");
}

void testColorRibbon()
{
    // ESC K 1 = yellow (band 4), ESC K 2 = magenta (band 1).
    // Auto-LF off so the CR below re-strikes the SAME line.
    ImageWriter iw(144, ImageWriter::PaperSize::Letter);
    iw.setAutoFeed(false);
    feed(iw, "\x1b" "K1M");
    assert(firstBand(iw.currentPage()) == 4);

    // Overprint magenta on the same spot: the bands OR into red (band 5).
    feed(iw, "\r\x1b" "K2M");
    bool sawRed = false;
    for (uint8_t v : iw.currentPage().pix)
        if ((v >> 5) == 5) { sawRed = true; break; }
    assert(sawRed);

    feed(iw, "\x1b" "K0");
    assert(std::string(iw.status().colorName) == "black");

    // Palette: blank paper is white, full-intensity black band is black,
    // and the yellow band subtracts only blue.
    uint8_t r = 0, g = 0, b = 0;
    ImageWriter::indexToRgb(0, r, g, b);
    assert(r == 255 && g == 255 && b == 255);
    ImageWriter::indexToRgb(static_cast<uint8_t>((7 << 5) | 0x1F), r, g, b);
    assert(r == 0 && g == 0 && b == 0);
    ImageWriter::indexToRgb(static_cast<uint8_t>((4 << 5) | 0x1F), r, g, b);
    assert(r == 255 && g == 255 && b == 0);

    std::printf("  ok: ESC K ribbon bands + subtractive overprint + palette\n");
}

void testBitImageGraphics()
{
    ImageWriter iw(144, ImageWriter::PaperSize::Letter);
    feed(iw, "\x1b" "E");                   // 12 cpi → 96 dpi graphics
    assert(iw.status().graphicsDpi == 96);

    feed(iw, "\x1b" "G0004");               // four dot columns follow
    assert(iw.status().inGraphics);
    for (int i = 0; i < 4; ++i) iw.printChar(0xFF);   // all 8 pins
    assert(!iw.status().inGraphics);

    // 4 columns x 8 pins, each dot covering 144/96 = 1.5 px horizontally
    // and 144/72 = 2 px vertically → a solid block, no gaps.
    const size_t ink = inkPixels(iw.currentPage());
    assert(ink >= 4 * 8 * 2);

    // A graphics byte must NOT be masked to 7 bits — bit 7 is pin 8.
    ImageWriter one(144, ImageWriter::PaperSize::Letter);
    feed(one, "\x1b" "E\x1b" "G0001");
    one.printChar(0x80);                    // bottom pin only
    assert(inkPixels(one.currentPage()) > 0);

    // …and the head advanced by exactly one dot at the active density.
    assert(one.status().headX > 0.25);
    assert(one.status().headX - 0.25 - (1.0 / 96.0) < 1e-9);

    // ESC C selects the LQ 3-byte column format (24 pins at 216 dpi).
    ImageWriter lq(144, ImageWriter::PaperSize::Letter);
    feed(lq, "\x1b" "E\x1b" "C0002");
    // …and it selects an LQ DENSITY: pitch index 2 | 8 = 10, which is
    // 192 dpi, not the 96 dpi of index 2. The status line read the density
    // out of a truncated 8-entry copy of the table with `printRes_ & 7`, so
    // every LQ pass reported its non-LQ twin.
    assert(lq.status().graphicsDpi == 192);
    for (int i = 0; i < 6; ++i) lq.printChar(0xFF);   // 2 columns x 3 bytes
    assert(!lq.status().inGraphics);
    assert(inkPixels(lq.currentPage()) > 0);

    std::printf("  ok: ESC G / ESC C bit images (8- and 24-pin columns)\n");
}

void testCommandFraming()
{
    // ESC R nnn c repeats one character; the odometer counts the 6 bytes
    // that actually crossed the cable, not the 8 characters printed.
    ImageWriter iw(144, ImageWriter::PaperSize::Letter);
    feed(iw, "\x1b" "R008*");
    assert(iw.bytesReceived() == 6);
    const double x = iw.status().headX;
    assert(x - 0.25 - 8.0 / 12.0 < 1e-9 && x > 0.25);   // 8 chars at 12 cpi

    // An unrecognised ESC command swallows only its own command byte —
    // the text after it must still print.
    ImageWriter unk(144, ImageWriter::PaperSize::Letter);
    feed(unk, "\x1b\x01" "A");
    assert(inkPixels(unk.currentPage()) > 0);

    // Pitch commands move both the character width and the graphics density.
    ImageWriter pitch(144, ImageWriter::PaperSize::Letter);
    feed(pitch, "\x1b" "n"); assert(pitch.status().graphicsDpi == 72);
    feed(pitch, "\x1b" "N"); assert(pitch.status().graphicsDpi == 80);
    feed(pitch, "\x1b" "Q"); assert(pitch.status().graphicsDpi == 136);
    assert(pitch.status().cpi == 17.0);

    // Style bits are reflected in the status readout the panel shows.
    feed(pitch, "\x1b" "!");
    assert(pitch.status().styleText.find("bold") != std::string::npos);
    feed(pitch, "\x1b" "\"");
    assert(pitch.status().styleText.find("bold") == std::string::npos);

    std::printf("  ok: ESC R expansion, unknown-command framing, pitch/style\n");
}

void testPaperHandling()
{
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);

    // FORM FEED on a blank sheet must not eject (matches the real button).
    iw.formFeed();
    assert(iw.completedPageCount() == 0);

    feed(iw, "X");
    iw.formFeed();
    assert(iw.completedPageCount() == 1);
    assert(iw.currentPageBlank());
    assert(inkPixels(iw.completedPage(0)) > 0);

    // A guest FF ($0C) ejects too.
    feed(iw, "Y\x0c");
    assert(iw.completedPageCount() == 2);

    // The stack is capped: older sheets roll off and are counted.
    for (size_t i = 0; i < ImageWriter::kMaxPages + 5; ++i) feed(iw, "Z\x0c");
    assert(iw.completedPageCount() == ImageWriter::kMaxPages);
    assert(iw.droppedPageCount() == 7);         // 2 + 37 ejected, 32 kept

    iw.clearAll();
    assert(iw.completedPageCount() == 0);
    assert(iw.droppedPageCount() == 0);
    assert(iw.bytesReceived() == 0);
    assert(iw.currentPageBlank());

    std::printf("  ok: form feed, guest FF, page cap, clear all\n");
}

void testRgbaExport()
{
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);
    feed(iw, "\x1b" "K0#");

    std::vector<uint8_t> rgba;
    ImageWriter::pageToRgba(iw.currentPage(), rgba);
    const auto& p = iw.currentPage();
    assert(rgba.size() == static_cast<size_t>(p.w) * p.h * 4);

    bool sawBlackInk = false, sawWhitePaper = false;
    for (size_t i = 0; i < p.pix.size(); ++i) {
        const uint8_t* c = &rgba[i * 4];
        assert(c[3] == 255);                    // opaque everywhere
        if (c[0] == 0 && c[1] == 0 && c[2] == 0)             sawBlackInk   = true;
        if (c[0] == 255 && c[1] == 255 && c[2] == 255)       sawWhitePaper = true;
    }
    assert(sawBlackInk && sawWhitePaper);

    // The output is sized from w*h but the loop used to run over pix.size(),
    // so a Page whose pixel buffer is LONGER than its declared geometry wrote
    // past the end of the caller's vector — a heap overflow driven by the
    // page, not by the caller. Both directions are pinned here: an oversized
    // buffer stops at w*h, and a short one fills the rest with bare paper.
    {
        ImageWriter::Page big;
        big.w = 4; big.h = 2;
        big.pix.assign(4 * 2 * 10, 0x1F);          // ten times too many pixels
        std::vector<uint8_t> outBig;
        ImageWriter::pageToRgba(big, outBig);
        assert(outBig.size() == 4u * 2u * 4u);

        ImageWriter::Page shortP;
        shortP.w = 4; shortP.h = 2;
        shortP.pix.assign(3, 0x1F);                // fewer than w*h
        std::vector<uint8_t> outShort;
        ImageWriter::pageToRgba(shortP, outShort);
        assert(outShort.size() == 4u * 2u * 4u);
        for (size_t i = 3 * 4; i < outShort.size(); ++i)
            assert(outShort[i] == 255);
    }

    std::printf("  ok: page → RGBA export (and the w*h bound both ways)\n");
}

void testSpoolSeam()
{
    // The UI streams bytes card → printer with drainSpoolFrom(); this is
    // the exact sequence MainWindow::pumpImageWriter() performs, using the
    // same cursor helper it calls.
    PrinterCard card(1);
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);
    size_t      consumed = 0;
    const void* source   = nullptr;

    auto pump = [&]() {
        std::vector<uint8_t> fresh;
        consumed = pom2::printerFeedCursor(source, consumed,
                                           &card, card.bytesWritten());
        consumed = card.drainSpoolFrom(consumed, fresh);
        if (!fresh.empty()) iw.printBytes(fresh.data(), fresh.size());
        return fresh.size();
    };

    assert(pump() == 0);                        // nothing spooled yet

    card.deviceSelectWrite(1, 'A');
    card.deviceSelectWrite(1, 'B');
    assert(pump() == 2);
    assert(iw.bytesReceived() == 2);
    assert(pump() == 0);                        // no double delivery

    card.deviceSelectWrite(1, 'C');
    assert(pump() == 1);
    assert(iw.bytesReceived() == 3);

    // "Clear spool" in the Printer panel rewinds the card behind our back;
    // the next poll must resynchronise instead of going deaf forever.
    card.clearSpool();
    assert(pump() == 0);
    card.deviceSelectWrite(1, 'D');
    assert(pump() == 1);
    assert(iw.bytesReceived() == 4);

    // ─── Source handover ────────────────────────────────────────────────
    // Regression: the cursor was re-seated at 0 on any source change, so a
    // source whose spool outlives its source status re-delivered the whole
    // thing. The SSC printer tap is exactly that — its spool is never
    // cleared by the app, and the "Feed ImageWriter printer" checkbox is a
    // one-click toggle. Two SSCs is the //c's default layout (slot 1 =
    // printer port, slot 2 = modem port), so unticking slot 1 handed the
    // source to slot 2 and printed the entire modem transcript.
    //
    // Modelled here with a second card standing in for the other source:
    // what matters is that it arrives already holding bytes.
    {
        PrinterCard a(1), b(2);
        ImageWriter pr(72, ImageWriter::PaperSize::Letter);
        size_t      cur = 0;
        const void* src = nullptr;

        auto drain = [&](PrinterCard& c) {
            std::vector<uint8_t> fresh;
            cur = pom2::printerFeedCursor(src, cur, &c, c.bytesWritten());
            cur = c.drainSpoolFrom(cur, fresh);
            if (!fresh.empty()) pr.printBytes(fresh.data(), fresh.size());
            return fresh.size();
        };

        // Frame 1: A is the source and has spooled nothing yet — which is
        // what the real pump always sees, since it runs from the first
        // frame and the ImageWriter is built in the MainWindow ctor.
        assert(drain(a) == 0);

        // Source B spools a session's worth while A is the live source.
        for (char ch : std::string("MODEM TRANSCRIPT"))
            b.deviceSelectWrite(1, static_cast<uint8_t>(ch));

        a.deviceSelectWrite(1, 'X');
        assert(drain(a) == 1);
        assert(pr.bytesReceived() == 1);

        // Hand over to B: it must adopt B's backlog, not print it.
        assert(drain(b) == 0);
        assert(pr.bytesReceived() == 1);
        // …and still deliver what B spools from here on.
        b.deviceSelectWrite(1, 'Y');
        assert(drain(b) == 1);
        assert(pr.bytesReceived() == 2);

        // Hand back to A: same rule, and A's earlier 'X' is not replayed.
        assert(drain(a) == 0);
        assert(pr.bytesReceived() == 2);

        // A source dropping out entirely (card unplugged / tap unticked)
        // and coming back must not replay either. That is the off/on
        // toggle that reprinted whole jobs.
        src = nullptr;                      // the no-source frame
        assert(drain(a) == 0);
        assert(pr.bytesReceived() == 2);
    }

    std::printf("  ok: drainSpoolFrom streaming + resync + source handover\n");
}

void testMechanismPacing()
{
    // The card delivers a line in one frame; the mechanism prints it at
    // 250 cps draft, so the page must build up over several ticks.
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);
    iw.setSpeed(ImageWriter::Speed::Draft);

    const char* line = "HELLO WORLD";              // 11 chars ≈ 44 ms
    iw.queueBytes(reinterpret_cast<const uint8_t*>(line), std::strlen(line));
    assert(iw.busy());
    assert(iw.pendingBytes() == 11);
    assert(iw.bytesReceived() == 0);               // nothing printed yet

    // One 60 Hz frame buys 16.667 ms, and a draft character costs 1/250 s =
    // 4.0 ms, so EXACTLY 4 characters land — the arithmetic this test has
    // always stated in prose while asserting only `> 0 && < 11`, which held
    // just as well for the 180 cps the model table had carried since
    // d20871c3 (3 characters). Pin the rate, not the range: 4 at 250 cps, 3
    // at 180. Apple's published figure is 250 (ImageWriter II Owner's Manual,
    // "Specifications"), which is also what the Speed combo promises the
    // user.
    iw.tick(1.0 / 60.0);
    const uint64_t afterOneFrame = iw.bytesReceived();
    assert(afterOneFrame == 4);
    assert(iw.busy());

    // Ticking past the line's print time drains it exactly once.
    for (int i = 0; i < 10; ++i) iw.tick(1.0 / 60.0);
    assert(!iw.busy());
    assert(iw.pendingBytes() == 0);
    assert(iw.bytesReceived() == 11);

    // A tick with nothing queued must not bank credit that would later
    // dump a whole line in one frame.
    iw.tick(5.0);
    iw.queueBytes(reinterpret_cast<const uint8_t*>(line), std::strlen(line));
    iw.tick(1.0 / 60.0);
    assert(iw.busy());
    iw.flushPending();
    assert(!iw.busy());
    assert(iw.bytesReceived() == 22);

    // NLQ is the slow head: same line, more frames.
    ImageWriter nlq(72, ImageWriter::PaperSize::Letter);
    nlq.setSpeed(ImageWriter::Speed::NLQ);
    nlq.queueBytes(reinterpret_cast<const uint8_t*>(line), std::strlen(line));
    nlq.tick(1.0 / 60.0);
    assert(nlq.bytesReceived() < afterOneFrame);

    // Instant is the old behaviour — everything lands the moment it is
    // queued and ticked, and switching to it never strands a job.
    ImageWriter fast(72, ImageWriter::PaperSize::Letter);
    fast.queueBytes(reinterpret_cast<const uint8_t*>(line), std::strlen(line));
    fast.setSpeed(ImageWriter::Speed::Instant);
    assert(!fast.busy());
    assert(fast.bytesReceived() == 11);

    // Power-cycling the printer throws the input buffer away with it.
    ImageWriter off(72, ImageWriter::PaperSize::Letter);
    off.queueBytes(reinterpret_cast<const uint8_t*>(line), std::strlen(line));
    off.resetPrinterHard();
    assert(!off.busy() && off.pendingBytes() == 0);
    off.tick(1.0);
    assert(off.bytesReceived() == 0);

    std::printf("  ok: mechanism pacing (draft / NLQ / instant / reset)\n");
}

void testCommandBoundsAndTabs()
{
    // Six defects found by auditing the port against the ImageWriter II
    // Technical Reference rather than only against greg-kennedy's
    // imagewriter.cpp. Four are inherited reference bugs that still put
    // wrong ink on paper, so POM2 deviates deliberately — the kind of
    // divergence CLAUDE.md asks to be commented at the site and pinned.
    const double kChar = 1.0 / 12.0;           // 12 cpi default cell

    // 1. HT goes to the NEAREST stop right of the head, not the farthest.
    //    Reference (imagewriter.cpp:1131-1141) keeps overwriting as it
    //    scans, so the first TAB jumped to the LAST stop and every later
    //    one was a no-op — every columnar report came out as one column.
    //
    //    The stops themselves are measured FROM THE LEFT MARGIN and numbered
    //    from 1: "Margin position column numbers start with 000, while tab
    //    position column numbers start with 001. Thus … a margin setting of 5
    //    starts each line at the same position as a tab setting of 6."
    //    (ImageWriter II Technical Reference, Setting a Line of Tab Stops.)
    //    POM2 measured them from the paper edge, zero-based — which is why
    //    the numbers below are margin + (n-1) cells and not n cells.
    {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        const double m = 0.25;                 // power-on left margin
        feed(iw, "\x1B(010,020,030.");         // stops at columns 10, 20, 30
        assert(std::abs(iw.status().headX - m) < 1e-9);
        feed(iw, "\t");
        assert(std::abs(iw.status().headX - (m +  9 * kChar)) < 1e-9);
        feed(iw, "\t");
        assert(std::abs(iw.status().headX - (m + 19 * kChar)) < 1e-9);
        feed(iw, "\t");
        assert(std::abs(iw.status().headX - (m + 29 * kChar)) < 1e-9);
    }

    // 1b. The manual's own worked equivalence, and the failure it hides.
    //     With the margin moved right, a stop numbered below the margin's own
    //     column used to land LEFT of the head and HT became a silent no-op.
    {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        feed(iw, "\x1B" "E");                  // elite, 12 cpi
        feed(iw, "\x1B" "L013");               // margin at column 13
        assert(std::abs(iw.status().headX - (ImageWriter::kHomeX + 13 * kChar)) < 1e-9);
        feed(iw, "\x1B(005,020.");             // tab columns 5 and 20
        feed(iw, "\t");
        // margin + (5-1) cells — a stop "before" the margin's own number is
        // still to the RIGHT of it, because the two scales differ by one.
        assert(std::abs(iw.status().headX - (ImageWriter::kHomeX + (13 + 4) * kChar)) < 1e-9);
        feed(iw, "\t");
        assert(std::abs(iw.status().headX - (ImageWriter::kHomeX + (13 + 19) * kChar)) < 1e-9);

        // ESC u adds one stop on the same scale, and ESC ) deletes by the
        // same number — all three sites have to agree or a stop can be set
        // and never deleted.
        feed(iw, "\x1B" "u010");
        feed(iw, "\r\t");
        assert(std::abs(iw.status().headX - (ImageWriter::kHomeX + (13 + 4) * kChar)) < 1e-9);
        feed(iw, "\t");
        assert(std::abs(iw.status().headX - (ImageWriter::kHomeX + (13 + 9) * kChar)) < 1e-9);
        feed(iw, "\x1B)010.");
        feed(iw, "\r\t\t");
        assert(std::abs(iw.status().headX - (ImageWriter::kHomeX + (13 + 19) * kChar)) < 1e-9);
    }

    // 2. Proportional character spacing — TWO commands with two different
    //    shapes, and a unit that is the pitch's dot, not a constant.
    //
    //    "To set spacing between characters from zero to nine dots in both
    //    proportional pitches, use ESC s n" — a MODE, every gap on the line.
    //    "To put extra spaces between individual characters, use ESC m, where
    //    m represents an ASCII numeral from 1 to 6 corresponding to the
    //    number of dot spaces to be inserted … If multiple ESC m commands are
    //    sent, the effect is cumulative" — a ONE-SHOT, at the point it sits.
    //    The manual's worked example uses both at once: "one dot space
    //    between each character but two spaces between the 'e' and the 'W'".
    //    (ImageWriter II Technical Reference, Proportional Character Spacing
    //    + Table 4-6.) The dot is the pitch's: Table 5-2 lists the two
    //    proportional pitches as 144 dpi (Pica, ESC p) and 160 dpi (Elite,
    //    ESC P).
    //
    //    This case used to assert ESC 3 as a PERSISTENT +3/120" added to
    //    every following advance — half right (it is not the reference's
    //    absolute `curX_ = n/unit`, which threw the head from 1.25" back to
    //    0.02"), half wrong in both the shape and the unit. It ruined the
    //    same justified line the reference's bug did, only more slowly.
    {
        // Baseline: what one 'X' advances by in proportional mode with no
        // extra intercharacter space. NOT hardcoded — since the character
        // ROMs landed, a proportional advance is the glyph's own escapement
        // (see docs/printer_plan.md phase A), so pinning a number here would
        // pin the font data rather than this command's behaviour.
        double plain = 0.0;
        {
            ImageWriter iw(144, ImageWriter::PaperSize::Letter);
            feed(iw, "\x1B" "p");
            feed(iw, "HELLO WORLD");
            const double b = iw.status().headX;
            feed(iw, "X");
            plain = iw.status().headX - b;
            assert(plain > 0.0);
        }

        // ESC m is a one-shot insertion: the head moves NOW, and the glyph
        // that follows advances by its own escapement, unchanged.
        {
            ImageWriter iw(144, ImageWriter::PaperSize::Letter);
            feed(iw, "\x1B" "p");              // Pica proportional, 144 dpi
            feed(iw, "HELLO WORLD");
            const double before = iw.status().headX;
            feed(iw, "\x1B" "3");
            assert(std::abs(iw.status().headX - (before + 3.0 / 144.0)) < 1e-9);
            const double gap = iw.status().headX;
            feed(iw, "X");
            assert(std::abs((iw.status().headX - gap) - plain) < 1e-9);

            // "the effect is cumulative" — two more commands, two more gaps.
            const double mark = iw.status().headX;
            feed(iw, "\x1B" "1\x1B" "2");
            assert(std::abs(iw.status().headX - (mark + 3.0 / 144.0)) < 1e-9);
        }

        // The unit follows the pitch: the same ESC 3 is 3/160" under ESC P.
        {
            ImageWriter iw(144, ImageWriter::PaperSize::Letter);
            feed(iw, "\x1B" "P");              // Elite proportional, 160 dpi
            feed(iw, "HELLO");
            const double before = iw.status().headX;
            feed(iw, "\x1B" "3");
            assert(std::abs(iw.status().headX - (before + 3.0 / 160.0)) < 1e-9);
        }

        // ESC s n is the mode, and its dot is the same one: every advance on
        // the line gains n/144" under ESC p.
        {
            ImageWriter iw(144, ImageWriter::PaperSize::Letter);
            feed(iw, "\x1B" "p\x1B" "s2");
            feed(iw, "HELLO WORLD");
            const double before = iw.status().headX;
            feed(iw, "X");
            assert(std::abs((iw.status().headX - before) -
                            (plain + 2.0 / 144.0)) < 1e-9);
            feed(iw, "X");
            assert(std::abs(iw.status().headX -
                            (before + 2 * (plain + 2.0 / 144.0))) < 1e-9);
        }

        // Neither command touches a fixed pitch — "these control codes work
        // only in the two proportional character pitches".
        {
            ImageWriter iw(144, ImageWriter::PaperSize::Letter);
            feed(iw, "\x1B" "N");              // Pica 10 cpi, fixed
            feed(iw, "HELLO");
            const double before = iw.status().headX;
            feed(iw, "\x1B" "3\x1B" "s4");
            assert(iw.status().headX == before);
            feed(iw, "X");
            assert(std::abs((iw.status().headX - before) - 0.1) < 1e-9);
        }
    }

    // 3. `ESC c` must not silently destroy the sheet on the platen. The
    //    reference could discard it (imagewriter.cpp:315) because it wrote
    //    every page to disk as it went; here the sheet exists nowhere
    //    else, so a short report with no trailing FF vanished the moment
    //    the next program sent its init.
    {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        feed(iw, "IMPORTANT REPORT");
        assert(!iw.currentPageBlank());
        assert(iw.completedPageCount() == 0);
        feed(iw, "\x1B" "c");
        assert(iw.completedPageCount() == 1);  // ejected, not binned
        assert(iw.currentPageBlank());         // fresh sheet on the platen

        // …but `ESC c` on a blank platen must not eject a blank sheet,
        // the same rule the FORM FEED button follows.
        feed(iw, "\x1B" "c");
        assert(iw.completedPageCount() == 1);
    }

    // 4. `ESC H 0000` — a zero-length page made every LF eject, so three
    //    line feeds produced three sheets and a real job rolled the whole
    //    32-page stack away in blanks.
    {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        feed(iw, "\x1B" "H0000");
        feed(iw, "X\nY\nZ\n");
        assert(iw.completedPageCount() == 0);
    }

    // 5. `ESC L nnn` — margin columns are ZERO-based and nnn IS the count.
    //    "This is called position 0 … The default value is 000" (Table 5-1),
    //    Table 5-2 gives the ranges as 000-071 … 000-135, and the worked
    //    example is unambiguous: "sets the left margin to the 36th character
    //    position (note that, since the first character position is in column
    //    0, the 36th position is in column 35): PRINT CHR$(27);"L035"".
    //    POM2 subtracted one, so every margin sat a whole character too far
    //    left and `ESC L 000` produced a negative one that clipped the first
    //    glyph. The clamp to the sheet stays — `ESC L 999` put the margin 83"
    //    out and every page came out blank, silently.
    {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        feed(iw, "\x1B" "L010");
        assert(std::abs(iw.status().headX - (ImageWriter::kHomeX + 10 * kChar)) < 1e-9);   // not 9
        // The manual's own example, at the manual's own pitch.
        feed(iw, "\x1B" "L035");
        assert(std::abs(iw.status().headX - (ImageWriter::kHomeX + 35 * kChar)) < 1e-9);
        // …and 000 is position 0 exactly, the power-on far-left travel —
        // where the head sits at power-on (kHomeX), not the paper edge: the
        // margin used to land 1/4" LEFT of the power-on position (2026-10-27).
        // Setting the margin does not RETRACT a head that is already past it
        // — the manual's model is that a new margin takes effect from the
        // next line — so ask the carriage to return and check where it lands.
        feed(iw, "\x1B" "L000");
        feed(iw, "\r");
        assert(std::abs(iw.status().headX - ImageWriter::kHomeX) < 1e-9);

        ImageWriter wide(144, ImageWriter::PaperSize::Letter);
        feed(wide, "\x1B" "L999");
        feed(wide, "HELLO");
        assert(inkPixels(wide.currentPage()) > 0);      // still on the paper

        ImageWriter zero(144, ImageWriter::PaperSize::Letter);
        feed(zero, "\x1B" "L000");
        assert(zero.status().headX >= 0.0);
        feed(zero, "HELLO");
        assert(inkPixels(zero.currentPage()) > 0);
    }

    // 7. `US n` (CONTROL-_) feeds n blank lines, and the count is the byte
    //    RIGHT AFTER US — there is no command selector. Table 5-11: "CTRL-_ n
    //    | 31 dn | 1F hn | Feeds 1 to 15 lines of blank paper (n = 1 to 9, :,
    //    ;, <, =, >, or ?)". POM2 decoded it like an ESC sequence, so only
    //    `US '3'` did anything at all — and that swallowed the next byte of
    //    text as its parameter.
    {
        const double kLine = 1.0 / 6.0;

        ImageWriter one(144, ImageWriter::PaperSize::Letter);
        one.setAutoFeed(false);
        const double y0 = one.status().headY;
        feed(one, "\x1F" "1");
        assert(std::abs(one.status().headY - (y0 + kLine)) < 1e-9);

        // '?' is 15 — the top of the range, and the byte that used to feed 0.
        ImageWriter fifteen(144, ImageWriter::PaperSize::Letter);
        fifteen.setAutoFeed(false);
        feed(fifteen, "\x1F" "?");
        assert(std::abs(fifteen.status().headY - 15 * kLine) < 1e-9);

        // '5' is five lines, and nothing after it is eaten.
        ImageWriter five(144, ImageWriter::PaperSize::Letter);
        five.setAutoFeed(false);
        feed(five, "\x1F" "5");
        assert(std::abs(five.status().headY - 5 * kLine) < 1e-9);

        // `US '3'` used to be the ONLY working spelling, and it ate the 'A'.
        ImageWriter three(144, ImageWriter::PaperSize::Letter);
        three.setAutoFeed(false);
        feed(three, "\x1F" "3AB");
        assert(std::abs(three.status().headY - 3 * kLine) < 1e-9);
        ImageWriter plainAB(144, ImageWriter::PaperSize::Letter);
        plainAB.setAutoFeed(false);
        feed(plainAB, "\x1F" "0AB");           // out of range: feeds nothing
        assert(plainAB.status().headY == 0.0);
        {
            // Same two glyphs, same place on the sheet — so both bytes
            // printed, not one.
            ImageWriter bare(144, ImageWriter::PaperSize::Letter);
            bare.setAutoFeed(false);
            feed(bare, "AB");
            assert(bare.status().headX == plainAB.status().headX);
            assert(bare.currentPage().pix == plainAB.currentPage().pix);
        }
    }

    // 8. `ESC v` (set top of form to the current position) is a KNOWN command
    //    POM2 has no page model for — Table 5-9. It must be dropped with its
    //    ESC and nothing else: it takes no parameter, so it may not eat the
    //    byte after it.
    {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        iw.setAutoFeed(false);
        feed(iw, "\x1B" "vAB");
        ImageWriter bare(144, ImageWriter::PaperSize::Letter);
        bare.setAutoFeed(false);
        feed(bare, "AB");
        assert(iw.currentPage().pix == bare.currentPage().pix);
        assert(iw.status().headX == bare.status().headX);
        assert(iw.status().headY == bare.status().headY);
    }

    // 9. Perforation skip is soft switch B-3, open (bit CLEAR) = skip, and
    //    the margin is HALF an inch top and bottom: "the printer skips over
    //    the last half inch (3 lines at 6 lines per inch) of a page and the
    //    top half inch of the following page". Table 5-12 names the two
    //    commands — "ESC D CTRL-@ CTRL-D … Perforation skip disabled / ESC Z
    //    CTRL-@ CTRL-D … Perforation skip enabled".
    //
    //    POM2 read it off switch A bit 4, which is A-5 (soft select
    //    response), with the opposite polarity and a quarter inch. So the
    //    manual's own enable did nothing, while `ESC D <0x10><0>` — bits a
    //    driver sets to restate the defaults — switched a margin ON.
    {
        // Power-on: no skip (SW 1-5 factory setting), so the sheet starts at
        // the very top and a fresh page has no margin.
        ImageWriter off(144, ImageWriter::PaperSize::Letter);
        assert(off.status().headY == 0.0);
        feed(off, "\x0C");
        assert(off.status().headY == 0.0);

        // ESC Z 00 04 — the manual's "perforation skip enabled". The skip
        // governs where the paper stops feeding, so it cannot retract a head
        // that is already on the sheet: the current page keeps its position
        // and the margin appears on the next one.
        ImageWriter on(144, ImageWriter::PaperSize::Letter);
        feedN(on, std::string("\x1B" "Z\x00\x04", 4));
        assert(on.status().headY == 0.0);
        feed(on, "\x0C");                      // and every following sheet
        assert(std::abs(on.status().headY - 0.5) < 1e-9);
        feed(on, "\x0C");
        assert(std::abs(on.status().headY - 0.5) < 1e-9);

        // ESC D 00 04 puts it back.
        feedN(on, std::string("\x1B" "D\x00\x04", 4));
        assert(on.status().headY == 0.0 ||
               on.status().headY == 0.5);      // the head does not move back…
        feed(on, "\x0C");                      // …but the next sheet has no
        assert(on.status().headY == 0.0);      //    margin

        // ESC D 10 00 — soft-select response off, a defaults restatement.
        // It must not touch the paper at all.
        ImageWriter restate(144, ImageWriter::PaperSize::Letter);
        feedN(restate, std::string("\x1B" "D\x10\x00", 4));
        assert(restate.status().headY == 0.0);
        feed(restate, "\x0C");
        assert(restate.status().headY == 0.0);
    }

    // 6. The stall watchdog must not fire on a byte that is merely SLOW.
    //    `ESC H 9999` + FF is honest mechanism time, and a flat 10 s cap
    //    cut it short and logged a STALL for a printer working correctly.
    //    (ESC H now clamps too, so this also checks the two interact.)
    {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        feed(iw, "\x1B" "H9999");
        const uint8_t ff = 0x0C;
        iw.queueBytes(&ff, 1);
        int ticks = 0;
        while (iw.busy() && ticks < 60 * 60) { iw.tick(1.0 / 60.0); ++ticks; }
        assert(!iw.busy());
        // Letter is 11" of transport at 5 ips = 2.2 s, well inside the
        // watchdog — the byte was affordable, not forced.
        assert(ticks / 60.0 < 9.0);
    }

    std::printf("  ok: HT/VT nearest stop, ESC 1-6 relative, ESC c keeps the "
                "sheet, ESC H/L clamped\n");
}

void testBoundedCatchUp()
{
    // Regression: past a 1 MiB backlog, queueBytes() called flushPending()
    // and printed the WHOLE backlog synchronously — on the UI thread, from
    // pumpImageWriter(). Measured from a real 6502: 0.6 s for an Applesoft
    // print loop, 5.4 s for random binary, 119 s for a form-feed storm,
    // all inside one frame. The credit cap in tick() bounds credited
    // *seconds*; it never bounded the *work*.
    //
    // The contract now: queueBytes() never prints, and each tick does a
    // bounded slice — capped in bytes AND in sheet ejects, because an
    // eject copies a whole page raster and so is orders of magnitude
    // dearer than a glyph.
    const size_t kOver = (1u << 20) + 4096;        // just past kMaxBacklog

    // 1. A 1 MiB+ dump of plain text: queueBytes prints nothing at all,
    //    and no single tick drains it either.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        const std::vector<uint8_t> blob(kOver, 'X');
        iw.queueBytes(blob.data(), blob.size());
        assert(iw.bytesReceived() == 0);           // NOT printed on the wire
        assert(iw.pendingBytes() == kOver);
        assert(iw.catchingUp());

        iw.tick(1.0 / 60.0);
        const uint64_t afterOne = iw.bytesReceived();
        assert(afterOne > 0);                      // it does make progress…
        assert(afterOne < kOver);                  // …but not all of it
        assert(afterOne <= (16u << 10));           // within the byte budget
    }

    // 2. A form-feed storm — the 119 s case. Every one-byte FF asks for a
    //    whole sheet, so the sheet budget, not the byte budget, is what
    //    has to bite. Bound ejects per tick, or one frame copies hundreds
    //    of page rasters.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        std::vector<uint8_t> ffs(kOver);
        for (size_t i = 0; i < ffs.size(); ++i)
            ffs[i] = (i % 2) ? 0x0C : 'A';         // ink, eject, ink, eject…
        iw.queueBytes(ffs.data(), ffs.size());
        assert(iw.completedPageCount() == 0);      // queueBytes ejected none

        const size_t before = iw.completedPageCount() + iw.droppedPageCount();
        iw.tick(1.0 / 60.0);
        const size_t ejected =
            iw.completedPageCount() + iw.droppedPageCount() - before;
        assert(ejected > 0);
        assert(ejected <= 4);                      // the per-tick sheet cap
    }

    // 3. Memory stays bounded even against a guest that outruns the
    //    catch-up rate. Dropping input truncates a printout, which is bad
    //    — but it is counted and traced, and the alternative (unbounded
    //    heap, or an unbounded synchronous flush) is worse.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        const std::vector<uint8_t> blob(1u << 20, 'Y');
        for (int i = 0; i < 8; ++i) iw.queueBytes(blob.data(), blob.size());
        assert(iw.pendingBytes() <= (4u << 20));
        assert(iw.droppedInputBytes() > 0);
    }

    // 4. Catch-up disarms once the backlog is cleared, so the printer goes
    //    back to Draft/NLQ pacing instead of staying flat out forever.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        const std::vector<uint8_t> blob(kOver, 'Z');
        iw.queueBytes(blob.data(), blob.size());
        assert(iw.catchingUp());
        for (int i = 0; i < 400 && iw.busy(); ++i) iw.tick(1.0 / 60.0);
        assert(!iw.busy());
        assert(!iw.catchingUp());

        // Back to paced: one frame buys ~4 characters, not the line.
        const char* line = "HELLO WORLD";
        iw.queueBytes(reinterpret_cast<const uint8_t*>(line), std::strlen(line));
        const uint64_t mark = iw.bytesReceived();
        iw.tick(1.0 / 60.0);
        assert(iw.bytesReceived() - mark < 11);
    }

    std::printf("  ok: backlog catch-up is bounded per tick (bytes, sheets, "
                "memory)\n");
}

void testAutoLineFeedDetection()
{
    // The SW A-8 question — feed on CR or not — has three right answers
    // depending on who is sending, and Auto settles it from the stream.
    // Regression: with the printer always feeding, Print Shop's colour
    // passes (separated by a bare CR so they overprint) marched down the
    // page as a coloured staircase instead of landing on one line.
    const double kLine = 1.0 / 6.0;

    // 1. Bare CR (a plain PR#n : PRINT) — the printer must feed, or the
    //    whole listing overprints one line.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        assert(iw.autoFeedMode() == ImageWriter::AutoFeed::Auto);
        assert(iw.autoFeedActive());
        feed(iw, "A\r");
        assert(std::abs(iw.status().headY - kLine) < 1e-9);
        feed(iw, "B\r");
        assert(std::abs(iw.status().headY - 2 * kLine) < 1e-9);
        assert(!iw.autoFeedLatchedOff());
    }

    // 2. CR+LF (every real driver, and the Grappler+ firmware) — one
    //    advance per line, not two, and the switch latches off.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        feed(iw, "A\r\n");
        assert(std::abs(iw.status().headY - kLine) < 1e-9);
        assert(iw.autoFeedLatchedOff());
        feed(iw, "B\r\n");
        assert(std::abs(iw.status().headY - 2 * kLine) < 1e-9);

        // 3. …and once latched, a bare CR overprints instead of feeding,
        //    which is what a colour pass needs.
        const double y = iw.status().headY;
        feed(iw, "\rC");
        assert(std::abs(iw.status().headY - y) < 1e-9);
        assert(std::abs(iw.status().headX - 0.25) > 1e-9);   // it did print
    }

    // 3b. The Diablo head latches the same way (bug hunt 2026-10-23): it
    //     swallowed the LF but kept feeding on every later bare CR, so a
    //     daisywheel driver's underline pass landed a line low.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setModel(pom2::IwModel::LaserWriterDiablo);
        iw.setSpeed(ImageWriter::Speed::Instant);
        const std::string job = "A\r\nTEXT";
        iw.printBytes(reinterpret_cast<const uint8_t*>(job.data()), job.size());
        assert(iw.autoFeedLatchedOff());
        const double y = iw.status().headY;
        const uint8_t cr = '\r';
        iw.printBytes(&cr, 1);
        assert(std::abs(iw.status().headY - y) < 1e-9 && "a bare CR overprints");
    }

    // 4. An LF that is NOT preceded by a CR still feeds.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        feed(iw, "\n");
        assert(std::abs(iw.status().headY - kLine) < 1e-9);
        assert(!iw.autoFeedLatchedOff());
    }

    // 5. Pinning the switch by hand still wins over the detector.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setAutoFeedMode(ImageWriter::AutoFeed::On);
        feed(iw, "A\r\n");                     // CR feeds, LF swallowed
        assert(std::abs(iw.status().headY - kLine) < 1e-9);
        assert(iw.autoFeedActive());           // stays on: not Auto

        ImageWriter off(72, ImageWriter::PaperSize::Letter);
        off.setAutoFeedMode(ImageWriter::AutoFeed::Off);
        feed(off, "A\r");
        assert(off.status().headY == 0.0);     // never feeds on CR
    }

    // 6. A power cycle re-arms the detector for the next job.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        feed(iw, "A\r\n");
        assert(iw.autoFeedLatchedOff());
        iw.resetPrinterHard();
        assert(!iw.autoFeedLatchedOff());
        assert(iw.autoFeedActive());
    }

    // 7. `ESC c` (initialize printer) re-arms it too — and it is the only
    //    thing a GUEST can send that does. Regression: the latch used to
    //    survive every reset the guest could reach, so it was scoped to
    //    the host session rather than the job. Job 1 in the CR+LF
    //    convention latched CR "don't feed"; job 2 sending bare CRs (a
    //    plain `PR#n : LIST`) then printed its whole listing overprinted
    //    onto one black line, unrecoverable from inside the guest.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        feed(iw, "REPORT\r\nTOTAL\r\n");           // job 1: CR+LF driver
        assert(iw.autoFeedLatchedOff());

        feed(iw, "\x1B" "c");                      // job 2 announces itself
        assert(!iw.autoFeedLatchedOff());
        assert(iw.autoFeedActive());

        const double y0 = iw.status().headY;
        feed(iw, "10 PRINT\r");                    // bare CR, as LIST emits
        assert(std::abs(iw.status().headY - (y0 + kLine)) < 1e-9);
    }

    // 8. …but a bare CR WITHOUT `ESC c` must still overprint. This is the
    //    guard on case 7: Print Shop separates its yellow/cyan/magenta
    //    passes with a bare CR and never sends `ESC c`, so re-arming on
    //    anything looser would march its colour passes down the page as a
    //    staircase — the exact bug the detector exists to prevent.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        feed(iw, "PASS1\r\n");
        assert(iw.autoFeedLatchedOff());
        const double y = iw.status().headY;
        feed(iw, "\rPASS2");                       // colour pass 2
        assert(std::abs(iw.status().headY - y) < 1e-9);
        assert(iw.autoFeedLatchedOff());
    }

    std::printf("  ok: line-feed-after-CR detection (bare CR / CR+LF / "
                "overprint / ESC c re-arm)\n");
}

void testNoUnaffordableByte()
{
    // Regression: the credit cap was a flat 1 s, but a form feed near the
    // top of a Letter sheet costs 2.2 s of paper transport — so that byte
    // could never be afforded, the queue stalled forever, and (with BUSY
    // wired back to the card) the guest hung in its firmware ACK loop.
    // Print Shop froze on every page eject.
    ImageWriter iw(72, ImageWriter::PaperSize::Letter);
    iw.setSpeed(ImageWriter::Speed::Draft);
    const uint8_t job[] = { 'H', 'I', 0x0C };       // two chars, then FF
    iw.queueBytes(job, sizeof job);
    for (int f = 0; f < 600; ++f) iw.tick(1.0 / 60.0);   // 10 s of frames
    assert(!iw.busy());
    assert(iw.pendingBytes() == 0);
    assert(iw.completedPageCount() == 1);          // the sheet came out

    // Same for the NLQ carriage return, whose slew from the right margin
    // is also longer than the old cap.
    ImageWriter nlq(72, ImageWriter::PaperSize::Ledger);   // 11 in wide
    nlq.setSpeed(ImageWriter::Speed::NLQ);
    const uint8_t wide[] = { 0x0C, 0x0D };
    nlq.queueBytes(wide, sizeof wide);
    for (int f = 0; f < 900; ++f) nlq.tick(1.0 / 60.0);
    assert(!nlq.busy());

    // And the belt-and-braces watchdog: whatever the cost model says, a
    // byte may not sit unprinted forever. Paper the size of a barn door
    // makes the form feed cost far more than any cap.
    ImageWriter big(72, ImageWriter::PaperSize::A3);
    big.setSpeed(ImageWriter::Speed::NLQ);
    const uint8_t ff[] = { 'X', 0x0C };
    big.queueBytes(ff, sizeof ff);
    for (int f = 0; f < 60 * 60; ++f) big.tick(1.0 / 60.0);   // 60 s
    assert(!big.busy());

    std::printf("  ok: no byte is ever unaffordable (form feed / NLQ CR)\n");
}

void testTraceClosedOnDestruction()
{
    // Regression: the printer owned the trace `FILE*` but had no
    // destructor, and `stopTrace()` was only ever reached from the
    // panel's checkbox. Quitting while tracing therefore stranded the
    // partial hex row inside `traceRow_` — it had never reached stdio, so
    // the C runtime's exit flush could not save it — and the file ended
    // with no footer. On the `POM2_TRACE_PRINTER=1` path (the one used to
    // capture a trace for a bug report) that meant every trace ended
    // truncated, with no way to tell it apart from one cut short by a
    // crash.
    const std::string path = "imagewriter_trace_dtor_test.log";
    std::remove(path.c_str());

    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        std::string err;
        assert(iw.startTrace(path, err));
        assert(iw.tracing());
        // Fewer than the 16 bytes that force a row flush, so the whole
        // row is still buffered when the printer goes away.
        feed(iw, "HI");
    }   // ← destructor: this is what used to lose the row

    std::FILE* f = std::fopen(path.c_str(), "rb");
    assert(f);
    std::string body;
    char buf[512];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) body.append(buf, n);
    std::fclose(f);
    std::remove(path.c_str());

    // The buffered row reached the file...
    assert(body.find("48 49") != std::string::npos);   // 'H' 'I'
    assert(body.find("|HI|") != std::string::npos);
    // ...and the trace says it ended on purpose.
    assert(body.find("# trace closed after 2 bytes") != std::string::npos);

    std::printf("  ok: trace flushed + closed when the printer is destroyed\n");
}

// 12. Parser hardening (bug-hunt 2026-07-28). Three ways a hostile or
//     corrupted stream used to wedge or corrupt the parser:
//       a) a non-digit inside an ESC G count went negative and the
//          uint32_t cast turned it into ~4 G bytes of graphics data —
//          the printer went deaf for the rest of the session;
//       b) ESC ' / ESC I left the previous command's parameter count
//          armed, so the next 1-6 printable characters were swallowed;
//       c) ESC r (reverse feed) + LFs walked the head to negative Y.
void testParserHardening()
{
    // a) ESC G with a corrupted digit must not wedge in graphics mode.
    {
        ImageWriter iw;
        feed(iw, "\x1BG0-10");                 // '-' is not a digit
        // Worst case the clamped count (0x0y10-ish) eats a few bytes —
        // definitely not 4 billion. Feed a small payload then text.
        for (int i = 0; i < 512; ++i) { const uint8_t b = 0xFF; iw.printBytes(&b, 1); }
        assert(!iw.status().inGraphics);
        feed(iw, "TEXT\r");
        assert(inkPixels(iw.currentPage()) > 0);
    }

    // b) ESC I right after a parametered command must not eat text. The
    //    stale parameter count used to swallow "HELL"; a whole custom-
    //    character load (ESC I … CTRL-D, see testCustomCharacters) now sits
    //    between the graphics and the text and must print nothing itself.
    {
        ImageWriter iw, ref;
        feedN(iw,  std::string("\x1BG0004\xFF\xFF\xFF\xFF\x1B-\x1BIAEZZZ", 19) +
                   std::string("\0\0\x04", 3) + "HELLO\r");
        feedN(ref, std::string("\x1BG0004\xFF\xFF\xFF\xFF\x1B-", 12) + "HELLO\r");
        assert(inkPixels(iw.currentPage()) == inkPixels(ref.currentPage()));
    }

    // c) Reverse feed clamps at the top edge and keeps paying (positive)
    //    paper-transport cost.
    {
        ImageWriter iw;
        feed(iw, "X\r\n\x1Br");                // one line down, reverse
        for (int i = 0; i < 50; ++i) feed(iw, "\n");
        assert(iw.status().headY >= 0.0);
    }

    std::printf("  ok: corrupted counts, ESC I framing and reverse feed "
                "are all bounded\n");
}

void testEjectInvalidatesSheetReferences()
{
    // Regression (heap use-after-free, confirmed under AddressSanitizer).
    // The ImageWriter panel bound
    //
    //     const Page& page = (shown < nDone) ? iw.completedPage(shown)
    //                                        : iw.currentPage();
    //
    // near the top of the frame and then, further down the SAME frame, its
    // "Print now" button called iw.flushPending() before handing `page` to
    // uploadPage(). Whatever the queue held, that call can eject, and an
    // eject invalidates the binding two different ways:
    //
    //   * newPage() push_back()s into pages_, which REALLOCATES — the
    //     reference dangles and uploadPage() read freed memory;
    //   * at the 32-sheet cap it first erase()s the front, which shifts
    //     without reallocating — nothing dangles, but every index then
    //     names a different sheet, so `shown`, `nDone` and the panel's
    //     texture cache key (droppedPageCount() + shown) stop agreeing.
    //
    // The panel is GL + Dear ImGui and cannot be driven headlessly, so what
    // is pinned here is the printer-side fact its ordering discipline
    // exists for. The discipline itself — mutate first, re-resolve after,
    // never hold a Page reference across a call into the printer — lives
    // next to the `Selection` helper in ImageWriter_ImGui.cpp.
    const uint8_t job[] = { 'Z', 0x0C };       // one inked line, then eject

    // 1. Ejecting reallocates: a reference taken before flushPending() does
    //    not survive it. The address is captured as an integer while it is
    //    still valid, so the comparison itself stays well defined.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        feed(iw, "A\x0C");
        assert(iw.completedPageCount() == 1);

        const auto first = reinterpret_cast<uintptr_t>(&iw.completedPage(0));
        size_t ejects = 0;
        while (reinterpret_cast<uintptr_t>(&iw.completedPage(0)) == first &&
               ejects < 8) {
            iw.queueBytes(job, sizeof job);
            iw.flushPending();                 // ← what the button calls
            ++ejects;
        }
        assert(ejects > 0);
        assert(reinterpret_cast<uintptr_t>(&iw.completedPage(0)) != first);
    }

    // 2. At the cap the stack shifts instead of growing: the sheet an index
    //    names changes underneath the caller, and so does the cache key,
    //    since droppedPageCount() moves with it. Sheets are told apart by
    //    how much ink they carry.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        for (size_t i = 0; i < ImageWriter::kMaxPages; ++i) {
            for (size_t c = 0; c <= i; ++c) feed(iw, "X");
            feed(iw, "\x0C");
        }
        assert(iw.completedPageCount() == ImageWriter::kMaxPages);
        assert(iw.droppedPageCount() == 0);

        const int    shown  = 0;               // the sheet the panel shows
        const size_t inkWas = inkPixels(iw.completedPage(shown));
        const size_t keyWas = iw.droppedPageCount() + shown;

        iw.queueBytes(job, sizeof job);
        iw.flushPending();                     // ← the button again

        assert(iw.completedPageCount() == ImageWriter::kMaxPages);
        assert(iw.droppedPageCount() == 1);
        assert(iw.droppedPageCount() + shown != keyWas);        // key moved…
        assert(inkPixels(iw.completedPage(shown)) != inkWas);    // …so did the
    }                                                            //   sheet

    std::printf("  ok: an eject invalidates both sheet references and sheet "
                "indices\n");
}

void testRepeatIsPacedNotAtomic()
{
    // Regression: `ESC R nnn c` expanded all nnn copies inside the single
    // input byte that completed the sequence — and `c` may itself be a form
    // feed. Neither catch-up budget can bound that (both are only checked
    // BETWEEN input bytes), and byteCost charged the terminating byte
    // nothing, because `numParam_ < neededParam_` still holds on it, so the
    // sequence ran free of credit on the paced path too.
    //
    // Measured for `PR#1 : PRINT CHR$(27);"R999";CHR$(12)`: 773 ms inside
    // ONE tick() at Letter/144 dpi and 13.8 s at Ledger/288 dpi, with 999
    // sheets ejected and 967 dropped — the user's whole tray gone in the
    // same frame, worse than the freeze the catch-up budgets were added to
    // fix.
    //
    // The contract: a repeat run is resumable state paced by byteCost like
    // any other printing, and every one of the 999 sheets still comes out.
    // Clamping the count is not a fix — a real printer prints 999
    // characters, and truncating a valid job is silent output corruption.
    const uint8_t job[] = { 0x1B, 'R', '9', '9', '9', 0x0C };

    // 1. Paced path. Six bytes is far under kMaxBacklog, so catch-up never
    //    arms and the credit cap is the only thing bounding the work.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        iw.queueBytes(job, sizeof job);
        assert(!iw.catchingUp());

        // One 60 Hz frame buys 16.7 ms and a Letter form feed is 2.2 s of
        // paper transport, so the frame that parses the command ejects
        // nothing at all — and still owes the run afterwards.
        iw.tick(1.0 / 60.0);
        assert(iw.completedPageCount() + iw.droppedPageCount() == 0);
        assert(iw.busy());
        assert(iw.pendingBytes() == 0);        // the six bytes are consumed…
        assert(iw.bytesReceived() == 6);       // …and the odometer is honest

        size_t ejected = 0, worstTick = 0;
        int    ticks   = 0;
        while (iw.busy() && ticks < 20000) {
            const size_t before =
                iw.completedPageCount() + iw.droppedPageCount();
            iw.tick(1.0);                      // a whole second at a time
            ejected = iw.completedPageCount() + iw.droppedPageCount();
            if (ejected - before > worstTick) worstTick = ejected - before;
            ++ticks;
        }
        assert(!iw.busy());
        assert(ejected == 999);                // every sheet that was asked
        assert(worstTick <= 2);                // …one or two per second of
        assert(ticks > 500);                   //   mechanism time, not 999
        assert(iw.bytesReceived() == 6);       // still six bytes on the wire
    }

    // 2. Catch-up path: the same command buried in a backlog past
    //    kMaxBacklog, where Draft/NLQ pacing is suspended. The per-tick
    //    SHEET budget has to bite on a repeat exactly as it does on a
    //    stream of form feeds.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        std::vector<uint8_t> blob((1u << 20) + 4096, 'X');
        std::memcpy(blob.data(), job, sizeof job);
        iw.queueBytes(blob.data(), blob.size());
        assert(iw.catchingUp());

        for (int i = 0; i < 8; ++i) {
            const size_t before =
                iw.completedPageCount() + iw.droppedPageCount();
            iw.tick(1.0 / 60.0);
            const size_t after =
                iw.completedPageCount() + iw.droppedPageCount();
            assert(after - before <= 4);       // kCatchUpSheets
        }
    }

    // 3. `ESC V nnnn c` / `ESC U nnnn abc` are the same shape at ten times
    //    the count. They eject nothing (a dot column never moves paper),
    //    but a backlog of them cost 1.4 s in ONE catch-up tick against
    //    9 ms for the same backlog of plain text, because every column ran
    //    free inside one input byte. Routed through the same resumable
    //    state they are ordinary bit-image bytes: paced, and priced at the
    //    dot-column rate.
    {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        const uint8_t escU[] = { 0x1B, 'U', '9','9','9','9', 0xFF,0xFF,0xFF };
        iw.queueBytes(escU, sizeof escU);

        iw.tick(1.0 / 60.0);
        assert(iw.busy());
        assert(iw.status().inGraphics);        // most of the run still owed
        assert(iw.bytesReceived() == 9);

        int ticks = 0;
        while (iw.busy() && ticks < 20000) { iw.tick(1.0); ++ticks; }
        assert(!iw.busy());
        assert(!iw.status().inGraphics);       // all 9999 columns laid down
        assert(iw.completedPageCount() + iw.droppedPageCount() == 0);
        assert(inkPixels(iw.currentPage()) > 0);
        assert(iw.bytesReceived() == 9);
    }

    // 4. The immediate entry points stay atomic: no mechanism sits between
    //    the byte and the paper there, so `printBytes` (and "Print now",
    //    and Speed::Instant) must run a repeat out before returning.
    {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        feed(iw, "\x1B" "R008*");
        assert(iw.status().headX - 0.25 - 8.0 / 12.0 < 1e-9);
        assert(!iw.busy());

        ImageWriter now(72, ImageWriter::PaperSize::Letter);
        now.setSpeed(ImageWriter::Speed::Draft);
        now.queueBytes(job, sizeof job);
        now.tick(1.0 / 60.0);                  // parses, ejects nothing
        assert(now.busy());
        now.flushPending();                    // "Print now"
        assert(!now.busy());
        assert(now.completedPageCount() + now.droppedPageCount() == 999);
    }

    std::printf("  ok: ESC R / ESC V / ESC U repeats are paced, not atomic\n");
}

} // namespace

// The carriage stops at the right margin — including in GRAPHICS.
//
// Found by fuzzing the control stream (bug hunt 8 round 2). `printBitGraph`
// advanced `curX_` per dot column with no margin test, while every other
// head-motion path in the file has one, so an over-long bit-image run walked
// the head off the sheet: `ESC V 9060 <col>` at 80 dpi parked it 113 inches
// out on an 8.5-inch page and the mechanism charged the full dot-column rate
// for all 9 060 columns — 22 emulated seconds of BUSY, printing nothing,
// because fillDots had already clipped every one of those dots away.
//
// Two properties, and the first is what makes the second safe:
//   1. OUTPUT NEUTRALITY. An over-long run must produce EXACTLY the page an
//      exactly-fitting run produces. Discarded, never wrapped — a wrapped bit
//      image is a corrupted one.
//   2. The head stops on the paper, and the run drains in about the time one
//      line of travel costs rather than fifteen.
void testGraphicsStopsAtTheRightMargin()
{
    const int    dpi      = 144;
    const double paperW   = 8.5;
    // ESC V nnnn c: repeat column `c` nnnn times. At the default pitch the
    // graphics density is 80 dpi, so a full 8.5" line is ~680 columns; ask
    // for 9999 and 4000, both far past it.
    auto runV = [&](const char* count, uint8_t col) {
        ImageWriter iw(dpi, ImageWriter::PaperSize::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        std::vector<uint8_t> job = { 0x1B, 'V' };
        for (const char* p = count; *p; ++p) job.push_back(static_cast<uint8_t>(*p));
        job.push_back(col);
        iw.queueBytes(job.data(), job.size());
        int ticks = 0;
        while ((iw.pendingBytes() || iw.pendingRepeats()) && ticks < 100000) {
            iw.tick(0.05);
            ++ticks;
        }
        assert(!iw.pendingBytes() && !iw.pendingRepeats());
        return std::make_pair(iw.currentPage().pix, ticks);
    };

    const auto huge  = runV("9999", 0xFF);
    const auto large = runV("4000", 0xFF);

    // 1. Same ink, both times: everything past the margin was already being
    //    thrown away by the raster clip, so dropping it earlier cannot move a
    //    single dot. (This is the assertion that would fail if the excess were
    //    wrapped to the next line instead of discarded.)
    assert(huge.first == large.first);
    // …and the page is not blank, so the comparison means something.
    bool anyInk = false;
    for (uint8_t v : huge.first) if (v) { anyInk = true; break; }
    assert(anyInk);

    // 2. Bounded time. One 8.5" line at 80 dpi Draft is well under a second of
    //    mechanism time; before the fix this took 454 ticks (22.7 s) for the
    //    9 060-column case and scaled with the count. Both counts must now
    //    cost the same — the head stops in the same place either way.
    assert(huge.second == large.second);
    assert(huge.second < 100);            // < 5 emulated seconds

    // 3. The head is on the paper.
    {
        ImageWriter iw(dpi, ImageWriter::PaperSize::Letter);
        const uint8_t job[] = { 0x1B, 'V', '9', '9', '9', '9', 0xFF };
        iw.queueBytes(job, sizeof job);
        for (int i = 0; i < 200 && (iw.pendingBytes() || iw.pendingRepeats()); ++i)
            iw.tick(0.05);
        assert(iw.status().headX <= paperW);
    }

    std::printf("  ok: bit-image runs stop at the right margin (same ink, "
                "bounded time)\n");
}

// ── The PACED drain has a work budget too, not only a credit one ────────
//
// tick() banks elapsed seconds and spends them against the cost model, which
// bounds how much MECHANISM TIME one tick may run through. It does not bound
// the WORK, and not every unit costs time: escape parameters are free, and so
// is every bit-image column past the right margin (the carriage is against
// the stop, the column is discarded). A guest that floods `ESC V 9999` past
// the margin therefore queued millions of zero-cost units, and one tick — on
// the UI thread, from pumpImageWriter() — drained the lot with the window
// frozen for it. The catch-up path has had a per-tick budget since the
// 1 MiB-backlog fix; this is the same budget on the paced path.
void testPacedDrainIsBounded()
{
    ImageWriter iw(144, ImageWriter::PaperSize::Letter);
    iw.setSpeed(ImageWriter::Speed::Draft);

    // 1. Park the head at the right margin, where columns become free. One
    //    over-long run does it, and it drains in bounded time (§ above).
    const uint8_t run[] = { 0x1B, 'V', '9', '9', '9', '9', 0xFF };
    iw.queueBytes(run, sizeof run);
    for (int i = 0; i < 400 && iw.busy(); ++i) iw.tick(0.05);
    assert(!iw.busy());

    // 2. 200 more such runs — about two million units, every one of them
    //    free, and only ~1.4 KiB of queue, so catch-up never arms and this
    //    is squarely the paced path.
    std::vector<uint8_t> flood;
    for (int i = 0; i < 200; ++i)
        flood.insert(flood.end(), run, run + sizeof run);
    iw.queueBytes(flood.data(), flood.size());
    assert(!iw.catchingUp());

    iw.tick(1.0 / 60.0);
    assert(iw.busy() && "one frame must not drain a two-million-unit flood");

    // 3. It still finishes — the budget delays the work, it never drops it.
    for (int i = 0; i < 2000 && iw.busy(); ++i) iw.tick(1.0 / 60.0);
    assert(!iw.busy());
    std::printf("  ok: the paced drain is bounded per tick as well\n");
}

// ── A Print Shop-shaped COLOUR job prints in colour, on one line ─────────
//
// This is the shape the 2026-07-26 trace captured from the real Print Shop's
// colour page, and the thing a user means by "does the ImageWriter II print
// in colour": three graphics passes, each preceded by its own `ESC K` band
// and separated by a BARE CR so they overprint the same line.
//
//   ESC T16 CR LF          advance one line
//   ESC K1 CR ESC G….      yellow  pass
//   ESC K3 CR ESC G….      cyan    pass   — bare CR: SAME line
//   ESC K2 CR ESC G….      magenta pass   — bare CR: SAME line
//
// Run in the DEFAULT AutoFeed::Auto, because that is what a user gets and
// because the whole point of Auto is to settle "does CR feed paper?" from
// the stream — get it wrong and the passes come out as a coloured staircase
// instead of one picture.
void testPrintShopColourPass()
{
    ImageWriter iw(144, ImageWriter::PaperSize::Letter);
    iw.setPowered(true);
    iw.setOnline(true);
    iw.setRibbon(ImageWriter::Ribbon::FourColour);

    std::vector<uint8_t> job;
    auto put = [&](const char* t) { for (const char* p = t; *p; ++p)
                                        job.push_back(uint8_t(*p)); };
    auto pass = [&](const char* escK, int cols) {
        put(escK);
        job.push_back(0x0D);                       // bare CR — same line
        char hdr[16];
        std::snprintf(hdr, sizeof(hdr), "\x1b" "G%04d", cols);
        put(hdr);
        for (int i = 0; i < cols; ++i) job.push_back(0xFF);
    };

    put("\x1b" "T16");
    put("\r\n");                                   // the CR+LF Auto learns from
    pass("\x1b" "K1", 396);                        // yellow
    pass("\x1b" "K3", 442);                        // cyan
    pass("\x1b" "K2", 326);                        // magenta
    job.push_back(0x0C);

    iw.queueBytes(job.data(), job.size());
    int ticks = 0;
    while ((iw.pendingBytes() || iw.pendingRepeats()) && ticks < 200000) {
        iw.tick(0.05);
        ++ticks;
    }
    assert(!iw.pendingBytes() && !iw.pendingRepeats());
    assert(iw.completedPageCount() >= 1);
    const ImageWriter::Page& page = iw.completedPage(0);

    // Which bands landed, and on which rows?
    long dots[8] = {0};
    int firstRow = 1 << 30, lastRow = -1;
    for (int y = 0; y < page.h; ++y)
        for (int x = 0; x < page.w; ++x) {
            const uint8_t v = page.pix[static_cast<size_t>(y) * page.w + x];
            if (!v) continue;
            ++dots[v >> 5];
            if (y < firstRow) firstRow = y;
            if (y > lastRow)  lastRow  = y;
        }

    // 1. ONE line. A staircase is the documented failure: 8 dots at 72 dpi
    //    is 16 rows on a 144 dpi page, so all three passes must share them.
    assert(lastRow - firstRow + 1 <= 16 &&
           "the three colour passes must overprint one line, not staircase");

    // 2. Real colour, mixed subtractively. Cyan is the widest pass, so it
    //    covers the other two: the page must show cyan alone where only it
    //    reaches, cyan|yellow = GREEN where the yellow pass ends, and all
    //    three = BLACK in the middle. Any of these missing means a band was
    //    dropped or the passes did not land on top of each other.
    assert(dots[2] > 0 && "cyan-only region missing");
    assert(dots[6] > 0 && "cyan|yellow (green) overprint missing");
    assert(dots[7] > 0 && "three-band (black) overprint missing");

    // 3. …and the palette turns those bands into actual colours.
    uint8_t r = 0, g = 0, b = 0;
    ImageWriter::indexToRgb(static_cast<uint8_t>((2 << 5) | 0x1F), r, g, b);
    assert(r == 0 && g == 255 && b == 255);          // cyan
    ImageWriter::indexToRgb(static_cast<uint8_t>((6 << 5) | 0x1F), r, g, b);
    assert(r == 0 && g == 255 && b == 0);            // green
    ImageWriter::indexToRgb(static_cast<uint8_t>((7 << 5) | 0x1F), r, g, b);
    assert(r == 0 && g == 0 && b == 0);              // black

    std::printf("  ok: Print Shop colour passes overprint one line "
                "(cyan %ld, green %ld, black %ld dots)\n",
                dots[2], dots[6], dots[7]);
}

// ── ESC V must not re-arm the 7-bit mask on a printer whose B-6 is open ──
// `ESC Z $00 $20` opens B-6 (the eighth data bit reaches the character
// generator — what any driver printing high-ASCII or MouseText does). The
// ESC V / ESC U repeat raised the mask for its pattern byte and restored a
// constant 0 afterwards, so from the first dot-column repeat on $8D was a
// carriage return again instead of a glyph.
static void testRepeatRestoresEighthBitSwitch()
{
    ImageWriter esc8(144, ImageWriter::PaperSize::Letter);
    const uint8_t open8[] = { 0x1B, 'Z', 0x00, 0x20 };
    const uint8_t escV[]  = { 0x1B, 'V', '0', '0', '0', '1', 0xFF };
    const uint8_t hi[]    = { 0x8D, 0x8D, 0x8D };
    esc8.printBytes(open8, sizeof open8);
    esc8.printBytes(escV,  sizeof escV);
    const double y = esc8.status().headY;
    const double x = esc8.status().headX;
    esc8.printBytes(hi, sizeof hi);
    assert(esc8.status().headY == y && "three $8D must be glyphs, not CR+LFs");
    assert(esc8.status().headX > x);

    // Control: with B-6 closed (the default) $8D is still a carriage return.
    ImageWriter def(144, ImageWriter::PaperSize::Letter);
    def.printBytes(escV, sizeof escV);
    const double y0 = def.status().headY;
    def.printBytes(hi, sizeof hi);
    assert(def.status().headY > y0);
    std::printf("  ESC V keeps switch B-6's eighth bit: OK\n");

    // A power-off in the middle of the run abandons it, and the mask
    // restore it owed with it: `ESC c` re-derives msb_, a power-off did
    // not, so the next job's bytes kept ESC V's mask. Both B-6 settings.
    for (const bool open : { false, true }) {
        ImageWriter iw(72, ImageWriter::PaperSize::Letter);
        iw.setPowered(true);
        if (open) iw.printBytes(open8, sizeof open8);
        iw.setSpeed(ImageWriter::Speed::Draft);
        const uint8_t longV[] = { 0x1B, 'V', '9', '9', '9', '9', 0xFF };
        iw.queueBytes(longV, sizeof longV);
        iw.tick(1.0 / 60.0);
        assert(iw.busy() && "the repeat run is still owed");
        iw.setPowered(false);
        iw.setPowered(true);
        iw.setSpeed(ImageWriter::Speed::Instant);
        const double y1 = iw.status().headY;
        iw.printBytes(hi, sizeof hi);
        assert((iw.status().headY == y1) == open &&
               "after a power-off mid ESC V, $8D follows switch B-6 again");
    }
    std::printf("  a power-off mid ESC V restores the B-6 mask: OK\n");
}

// ── Epson ESC R (charset) must not cancel ESC N (skip over perforation) ──
// The ESC/P charset handler ran the whole C. Itoh updateSwitch(), whose
// other half re-derives the page window from switch B-3 — which an FX-80
// spells as ESC N / ESC O instead. Selecting a character set therefore
// wiped the skip and the form came back an inch longer.
static void testEpsonCharsetKeepsPerforationSkip()
{
    auto headYAfter66LF = [](bool escN, bool escR) {
        ImageWriter fx(144, ImageWriter::PaperSize::Letter);
        fx.setModel(pom2::IwModel::EpsonFX80);
        const uint8_t n[] = { 0x1B, 'N', 6 };
        const uint8_t r[] = { 0x1B, 'R', 0 };
        if (escN) fx.printBytes(n, sizeof n);
        if (escR) fx.printBytes(r, sizeof r);
        for (int i = 0; i < 66; ++i) fx.printChar(0x0A);
        return fx.status().headY;
    };
    const double plain = headYAfter66LF(false, false);
    const double skip  = headYAfter66LF(true,  false);
    const double both  = headYAfter66LF(true,  true);
    assert(skip > plain && "ESC N 6 must leave the head an inch down the next sheet");
    assert(both == skip && "ESC R must not cancel the skip ESC N set");
    std::printf("  Epson ESC R keeps ESC N's skip: OK\n");
}

// ── DMP: ESC g has no hardware, its graphics body must still be eaten ────
// The head drops a command it lacks after collecting its parameters; for
// ESC g that left the nnn×8 data bytes streaming on as text. Same rule as
// the ESC/P gates: consume the body, print nothing.
static void testDmpSwallowsEscGBody()
{
    ImageWriter dmp(144, ImageWriter::PaperSize::Letter);
    dmp.setModel(pom2::IwModel::AppleDMP);
    const uint8_t escG[] = { 0x1B, 'g', '0', '0', '1' };
    dmp.printBytes(escG, sizeof escG);
    const double x = dmp.status().headX, y = dmp.status().headY;
    const uint8_t body[] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
    dmp.printBytes(body, sizeof body);
    assert(dmp.status().headX == x && dmp.status().headY == y &&
           "ESC g's data bytes printed as text on the DMP");
    // ...and the byte AFTER the body is text again.
    const uint8_t a[] = { 'A' };
    dmp.printBytes(a, sizeof a);
    assert(dmp.status().headX > x);
    std::printf("  DMP eats ESC g's graphics body: OK\n");
}

// ── Bug hunt #10: ESC/P proportional, master select, tab rack, A-8 ──────
static void testEscPProportionalIsConsumed()
{
    auto run = [](pom2::IwModel m, bool escP) {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        iw.setModel(m);
        if (escP) { const uint8_t s[] = { 0x1B, 'p', 0x01 }; iw.printBytes(s, 3); }
        feed(iw, "X");
        return std::make_pair(inkPixels(iw.currentPage()), iw.status());
    };
    for (pom2::IwModel m : { pom2::IwModel::EpsonFX80, pom2::IwModel::EpsonRX80 }) {
        const auto lone = run(m, false), withP = run(m, true);
        assert(withP.first == lone.first &&
               "ESC p's parameter byte printed as a glyph");
        assert(withP.second.headX == lone.second.headX &&
               "ESC p's parameter byte advanced the head");
        const bool prop = withP.second.styleText.find("proportional") != std::string::npos;
        assert(prop == (m == pom2::IwModel::EpsonFX80) &&
               "proportional must engage on the FX-80 and not on the RX-80");
    }
    std::printf("  ESC p is consumed, proportional follows the head's capability: OK\n");
}

static void testEscPMasterSelectMask()
{
    auto style = [](std::initializer_list<uint8_t> bytes, pom2::IwModel m = pom2::IwModel::EpsonFX80) {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        iw.setModel(m);
        std::vector<uint8_t> v(bytes);
        iw.printBytes(v.data(), v.size());
        return iw.status().styleText;
    };
    assert(style({ 0x1B, '4', 0x1B, '!', 0x00 }).find("italic") == std::string::npos &&
           "ESC ! 0 must clear an ESC 4 italic");
    assert(style({ 0x1B, '!', 0x40 }).find("italic") != std::string::npos &&
           "ESC ! $40 must italicise");
    assert(style({ 0x1B, '!', 0x02 }).find("proportional") != std::string::npos &&
           "ESC ! $02 must select proportional on the FX-80");
    assert(style({ 0x1B, '!', 0x02 }, pom2::IwModel::EpsonRX80).find("proportional") == std::string::npos &&
           "the RX-80 has no proportional to select");
    std::printf("  ESC ! masks italic and proportional: OK\n");
}

static void testTabRackOverflowStaysInsideTheCommand()
{
    ImageWriter iw(144, ImageWriter::PaperSize::Letter);
    std::string s = "\x1b(";
    for (int i = 1; i <= 36; ++i) {
        char buf[8]; std::snprintf(buf, sizeof buf, "%03d", i * 2);
        s += buf; s += (i < 36) ? ',' : '.';
    }
    feedN(iw, s);
    assert(inkPixels(iw.currentPage()) == 0 &&
           "the stops past the 32nd printed into the document as text");
    assert(iw.status().headX == iw.status().headX && iw.status().headX < 0.3 &&
           "the head must still be at the left margin");
    std::printf("  a 36-stop ESC ( stays inside the command: OK\n");
}

static void testLfAfterCrSwitchDoesNotStack()
{
    ImageWriter iw(144, ImageWriter::PaperSize::Letter);
    // Open B-6 (what any driver printing high-ASCII does), then close A-8
    // through ESC D — the documented "line feed after CR".
    const uint8_t open[]  = { 0x1B, 'Z', 0x00, 0x20 };
    const uint8_t setA8[] = { 0x1B, 'D', 0x80, 0x00 };
    iw.printBytes(open, sizeof open);
    iw.printBytes(setA8, sizeof setA8);
    const double y0 = iw.status().headY;
    const double line = iw.status().lineSpacing;
    iw.printChar(0x0D);                     // one bare CR
    const double dy = iw.status().headY - y0;
    assert(std::fabs(dy - line) < 1e-6 &&
           "a bare CR with A-8 closed fed two lines");
    iw.printChar(0x0D); iw.printChar(0x0A);  // CR + LF: the DIP double-space
    assert(std::fabs((iw.status().headY - y0) - 3 * line) < 1e-6 &&
           "a guest LF after the switch's own feed is a real second feed");
    std::printf("  A-8 line feed does not stack with AutoFeed: OK\n");
}

// Bug hunt 2026-09-29. The C. Itoh B-6 switch masks bit 7 of TEXT, and the
// mask ran on the Epson / Diablo parsers' raw binary parameters too: an FX-80
// `ESC K 0xE0 0x01` (a full 480-column line) became 352 columns with 128
// graphics bytes printed as text, and `ESC J 216` fed 88/216".
static void testEpsonBinaryParamsKeepBit7()
{
    {
        ImageWriter iw(72);
        iw.setModel(pom2::IwModel::EpsonFX80);
        iw.setSpeed(ImageWriter::Speed::Instant);
        std::vector<uint8_t> b = { 0x1B, 'K', 0xE0, 0x01 };
        b.insert(b.end(), 480, 0x01);
        iw.printBytes(b.data(), b.size());
        assert(std::fabs(iw.status().headX - (0.25 + 480.0 / 60.0)) < 0.02 &&
               "ESC K lost bit 7 of its column count");
    }
    {
        ImageWriter iw(72);
        iw.setModel(pom2::IwModel::EpsonFX80);
        iw.setSpeed(ImageWriter::Speed::Instant);
        const double y0 = iw.status().headY;
        const uint8_t j[] = { 0x1B, 'J', 216 };
        iw.printBytes(j, sizeof j);
        assert(std::fabs((iw.status().headY - y0) - 1.0) < 1e-6 &&
               "ESC J lost bit 7 of its feed");
    }
    std::printf("  Epson binary parameters keep bit 7: OK\n");
}

// Parameter bytes are register loads, not mechanism moves. byteCost charged
// an Epson/Diablo parameter of 12 as a form-feed slew: every `ESC A 12` (the
// standard 1/6" spacing) held the paced drain — and a Grappler+'s BUSY line
// with it — for ~2.2 s.
static void testEpsonParamBytesCostNothing()
{
    auto drain = [](pom2::IwModel m, std::vector<uint8_t> b) {
        ImageWriter iw(72);
        iw.setModel(m);
        iw.setSpeed(ImageWriter::Speed::Draft);
        iw.queueBytes(b.data(), b.size());
        double t = 0.0;
        while (iw.busy() && t < 10.0) { iw.tick(0.001); t += 0.001; }
        return t;
    };
    assert(drain(pom2::IwModel::EpsonFX80, { 0x1B, 'A', 12, 'X' }) < 0.5 &&
           "ESC A 12 was charged a form feed");
    assert(drain(pom2::IwModel::LaserWriterDiablo, { 0x1B, 0x1E, 12, 'X' }) < 0.5 &&
           "Diablo ESC RS 12 was charged a form feed");
    std::printf("  Epson / Diablo parameter bytes cost no mechanism time: OK\n");
}

// ImageWriter II Technical Reference, ch. 7 — custom characters. The
// manual's own example: "ESC - ESC I A E Z Z Z CTRL-@ CTRL-@ CTRL-D"
// loads, on the A key, three columns of $5A (Z) and two blank ones, using
// the top eight wires; ESC ' prints from the custom set, ESC $ goes back.
void testCustomCharacters()
{
    const std::string load = std::string("\x1B-\x1BIAEZZZ", 9) +
                             std::string("\0\0\x04", 3);
    auto ink = [](const std::string& stream) {
        ImageWriter iw;
        iw.printBytes(reinterpret_cast<const uint8_t*>(stream.data()), stream.size());
        return inkPixels(iw.currentPage());
    };
    const size_t standardA = ink("A");
    const size_t standardB = ink("B");
    assert(standardA > 0);

    // Loading prints nothing: every byte up to CTRL-D is the definition.
    assert(ink(load) == 0);

    // The custom A: 12 dots (3 columns × 4) — not the standard A.
    const size_t customA = ink(load + "\x1B'A");
    assert(customA > 0 && customA != standardA);
    // The same shape loaded on another key prints the same ink.
    const size_t customQ = ink(std::string("\x1B-\x1BIQEZZZ", 9) +
                               std::string("\0\0\x04", 3) + "\x1B'Q");
    assert(customQ == customA);
    // An undefined key in the custom font prints its standard character.
    assert(ink(load + "\x1B'B") == standardB);
    // ESC $ returns to the standard font: the second A is a standard one.
    // (Not an exact sum — it lands at a fractional x, and the raster
    // rounds its dots differently there.)
    {
        const size_t both = ink(load + "\x1B'A\x1B$A");
        assert(both > customA + standardA / 2 && both < customA + standardA * 2);
        assert(ink(load + "\x1B'A\x1B$") == customA);
    }
    // A software reset keeps the set (ch. 7) but returns to standard text.
    assert(ink(load + "\x1B" "c" "\x1B'A") == customA);
    assert(ink(load + "\x1B'\x1B" "cA") == standardA);

    // High ASCII: with the 8-dot maximum a key may be 160-239, fetched by
    // ESC * with the plain character 128 below it (193 → 'A').
    const std::string loadHigh = std::string("\x1B-\x1BI\xC1" "EZZZ", 9) +
                                 std::string("\0\0\x04", 3);
    assert(ink(loadHigh + "\x1B*A") == customA);
    assert(ink(loadHigh + "\x1B'A") == standardA);   // A itself is not defined

    // Wires 2-9 (lower-case width code): the same dots, one wire lower.
    {
        ImageWriter top, low;
        const std::string lowLoad = std::string("\x1B-\x1BIAeZZZ", 9) +
                                    std::string("\0\0\x04", 3);
        feedN(top, load + "\x1B'A");
        feedN(low, lowLoad + "\x1B'A");
        assert(inkPixels(low.currentPage()) == inkPixels(top.currentPage()));
        assert(low.currentPage().pix != top.currentPage().pix);
    }

    // ESC - erases a previous set; power-off loses it.
    assert(ink(load + "\x1B-\x1B'A") == standardA);
    {
        ImageWriter iw;
        feedN(iw, load);
        iw.setPowered(false);
        iw.setPowered(true);
        feedN(iw, "\x1B'A");
        assert(inkPixels(iw.currentPage()) == standardA);
    }
    // A load cut off by power-off does not eat the next job: before, the
    // printer came back still collecting key/width/data bytes.
    {
        ImageWriter iw;
        feedN(iw, std::string("\x1B-\x1BIAE", 6));
        iw.setPowered(false);
        iw.setPowered(true);
        feedN(iw, "A");
        assert(inkPixels(iw.currentPage()) == standardA);
    }
    std::printf("  custom characters (ESC - / ESC I … CTRL-D / ESC ' / ESC * / ESC $): OK\n");
}

// The completed-sheet stack is bounded in BYTES as well as in sheets (bug
// hunt 2026-11-18). The count alone bounded nothing: the form length is the
// guest's (`ESC H`) and one 10" x 69" sheet at 300 dpi is ~62 MB, so the 32
// the count allowed were ~2 GB.
static void testPageStackIsBoundedInBytes()
{
    ImageWriter iw(ImageWriter::kMaxDpi, ImageWriter::PaperSize::Letter);
    iw.setPaperDimensions(ImageWriter::kMaxPaperWidthIn,
                          ImageWriter::kMaxPaperLengthIn);
    const size_t sheet = iw.currentPage().pix.size();
    assert(sheet > (48u << 20));                 // the premise: a huge sheet
    const size_t fit = ImageWriter::kMaxPageStackBytes / sheet;
    assert(fit >= 1 && fit < ImageWriter::kMaxPages);

    for (size_t i = 0; i < fit + 2; ++i) {
        feed(iw, "Z\x0c");
        assert(iw.completedPageBytes() <= ImageWriter::kMaxPageStackBytes);
    }
    // Oldest first, and counted — the rule the sheet cap already follows,
    // which is what the archiver and the panel's cache key rely on.
    assert(iw.completedPageCount() == fit);
    assert(iw.droppedPageCount() == 2);
    assert(iw.sheetsEjected() == fit + 2);
    std::printf("  ok: the sheet stack holds %zu of %zu MB sheets, not %zu\n",
                fit, sheet >> 20, ImageWriter::kMaxPages);
}

static bool testFunctionalBoundaries()
{
    bool ok = true;
    const auto check = [&](bool passed, const char* message) {
        if (!passed) {
            std::fprintf(stderr, "FAIL: %s\n", message);
            ok = false;
        }
    };
    using Paper = ImageWriter::PaperSize;
    {
        ImageWriter iw(72, Paper::Letter);
        const uint8_t white[] = {255, 255};
        check(iw.adoptRenderedPage(white, 2, 1) && iw.currentPageBlank(),
              "white pixels from the renderer are bare paper");
        iw.formFeed();
        check(iw.completedPageCount() == 0, "the panel still leaves bare paper on the platen");
        iw.ejectRenderedPage();
        check(iw.completedPageCount() == 1 && inkPixels(iw.completedPage(0)) == 0,
              "an explicit showpage still ejects a blank sheet");
    }
    {
        ImageWriter iw(72, Paper::Letter);
        const uint8_t first[] = {0, 0, 0, 0};
        const uint8_t next[] = {0};
        iw.adoptRenderedPage(first, 2, 2);
        iw.adoptRenderedPage(next, 1, 1);
        check(inkPixels(iw.currentPage()) == 1, "a smaller rendered page replaces the entire previous raster");
    }
    {
        ImageWriter::Page partial;
        partial.w = 2;
        partial.h = 1;
        partial.pix = {255};
        std::vector<uint8_t> rgba(8, 77);
        ImageWriter::pageToRgba(partial, rgba);
        check(rgba == std::vector<uint8_t>{0, 0, 0, 255, 255, 255, 255, 255},
              "missing pixels in an export are opaque white even when reusing the output buffer");
    }
    {
        ImageWriter iw(72, Paper::Letter);
        iw.setSpeed(ImageWriter::Speed::Draft);
        const uint8_t glyph = 'X';
        iw.queueBytes(&glyph, 1);
        const uint64_t need = iw.cyclesUntilNextUnit();
        iw.advance(need * 4);
        iw.queueBytes(&glyph, 1);
        check(iw.cyclesUntilNextUnit() == need, "excess cycles from a completed job are not spent on the next job");
    }
    {
        ImageWriter iw(72, Paper::Letter);
        feed(iw, "\x1b" "G0002");
        const uint8_t columns[] = {'Z', 'Z'};
        iw.queueBytes(columns, sizeof columns);
        iw.setPowered(false);
        iw.setPowered(true);
        iw.flushPending();
        check(iw.currentPageBlank() && iw.bytesReceived() == 6,
              "powering off cancels the buffered tail of an abandoned command");
    }
    {
        ImageWriter iw(72, Paper::Letter);
        const uint8_t glyph = 'X';
        iw.setOnline(false);
        iw.queueBytes(&glyph, 1);
        const bool rejected = !iw.busy();
        iw.setOnline(true);
        iw.flushPending();
        check(rejected && iw.currentPageBlank(), "bytes sent offline cannot print after selecting the printer");
    }
    {
        ImageWriter iw(72, Paper::Letter);
        iw.setModel(pom2::IwModel::EpsonFX80);
        feedN(iw, std::string("\x1b" "Z\x01\x00", 4));
        check(iw.status().inGraphics && iw.status().graphicsDpi == 240,
              "the front panel reports the Epson density of the active graphics command");
    }
    {
        ImageWriter iw(72, Paper::Letter);
        iw.setModel(pom2::IwModel::EpsonFX80);
        feedN(iw, "\x1b" "3\x0c" "\x1b" "N\x80");
        feedN(iw, std::string(100, '\n'));
        check(iw.completedPageCount() == 0 && std::abs(iw.status().headY - 100.0 / 18) < 1e-9,
              "an Epson skip count above 127 does not shorten the form");
    }
    {
        ImageWriter iw(72, Paper::Count);
        check(iw.paperSize() == Paper::Letter && iw.pageWidth() == 612,
              "the fallback paper kind agrees with its Letter raster");
    }
    return ok;
}

int main()
{
    if (!testFunctionalBoundaries()) return 1;
    testEscPProportionalIsConsumed();
    testEscPMasterSelectMask();
    testTabRackOverflowStaysInsideTheCommand();
    testLfAfterCrSwitchDoesNotStack();
    testDmpSwallowsEscGBody();
    testRepeatRestoresEighthBitSwitch();
    testEpsonCharsetKeepsPerforationSkip();
    std::printf("ImageWriter smoke test\n");
    testPaperGeometry();
    testTextAndHighBit();
    testColorRibbon();
    testBitImageGraphics();
    testCommandFraming();
    testCustomCharacters();
    testPaperHandling();
    testRgbaExport();
    testSpoolSeam();
    testMechanismPacing();
    testCommandBoundsAndTabs();
    testBoundedCatchUp();
    testAutoLineFeedDetection();
    testNoUnaffordableByte();
    testTraceClosedOnDestruction();
    testParserHardening();
    testEjectInvalidatesSheetReferences();
    testRepeatIsPacedNotAtomic();
    testGraphicsStopsAtTheRightMargin();
    testPacedDrainIsBounded();
    testPrintShopColourPass();
    testEpsonBinaryParamsKeepBit7();
    testEpsonParamBytesCostNothing();
    testPageStackIsBoundedInBytes();
    std::printf("PASS\n");
    return 0;
}
