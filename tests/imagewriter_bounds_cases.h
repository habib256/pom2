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

// imagewriter_bounds_cases.h — the page stack's byte bound and the
// functional boundaries of the 2026-12-08 hunt, included by
// imagewriter_smoke_test.cpp (one translation unit: it uses that file's
// helpers). Split out on 2026-12-08 to keep the test file under its
// size ceiling (tools/file_size_budget.txt), as debugger_test.cpp does.
#pragma once

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>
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
