// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// CARDS-011: what bug hunt #15 left on the ImageWriter — unassigned control
// codes, Epson double strike, the 8-inch carriage, the paper size. Its own
// file: imagewriter_smoke_test.cpp sits at the 2000-line ceiling.

#include "ImageWriter.h"
#include "ImageWriterRom.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

using pom2::ImageWriter;

namespace {

void feed(ImageWriter& iw, const char* s)
{
    iw.printBytes(reinterpret_cast<const uint8_t*>(s), std::strlen(s));
}

size_t inkPixels(const ImageWriter::Page& p)
{
    size_t n = 0;
    for (uint8_t v : p.pix) if (v != 0) ++n;
    return n;
}

void testImageWriterResidue()
{
    // An unassigned control code is ignored, not drawn as CP437 art.
    {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        const double x = iw.status().headX;
        const uint8_t ctl[] = { 0x01, 0x02, 0x10, 0x15, 0x1C, 0x1E };
        iw.printBytes(ctl, sizeof ctl);
        assert(inkPixels(iw.currentPage()) == 0 && iw.status().headX == x &&
               "unassigned control codes printed as glyphs");
    }
    // Epson double strike (ESC G) leaves more ink than a single pass.
    {
        auto ink = [](bool dbl) {
            ImageWriter iw(144, ImageWriter::PaperSize::Letter);
            iw.setModel(pom2::IwModel::EpsonFX80);
            if (dbl) { const uint8_t g[] = { 0x1B, 'G' }; iw.printBytes(g, 2); }
            feed(iw, "HHHH");
            return inkPixels(iw.currentPage());
        };
        assert(ink(true) > ink(false) && "ESC G double strike was a no-op");
    }
    // The carriage: an 8-inch line from the 1/4" margin, on Letter too —
    // 80 columns at Pica, 96 at the II's power-on Elite 12 cpi.
    {
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        const double y0 = iw.status().headY;
        const int cols = static_cast<int>(std::lround(8.0 * iw.status().cpi));
        feed(iw, std::string(static_cast<size_t>(cols - 1), 'H').c_str());
        assert(iw.status().headY == y0 && "an 8-inch line holds its columns");
        const double x0 = iw.status().headX;
        feed(iw, "H");
        assert(iw.status().headX > x0 && "the last column fits: the carriage waits");
        feed(iw, "H");
        // [B] TR pp. 34 / 79: a full line returns the CARRIAGE and, by
        // default, does NOT feed — "each line of text overprints the
        // previous line". The feed is soft switch A-6, set by ESC D SP NUL.
        // This assertion read `headY > y0` and pinned the opposite.
        // `docs/audits/parite-imagewriter-2026-11-01.md`, constat 1.
        assert(iw.status().headY == y0 &&
               "a full line overprints by default: the paper does not move");
        assert(iw.status().headX < x0 && "but the carriage does return");
    }
    {   // ...and with A-6 set, it feeds, which is what the switch is for.
        ImageWriter iw(144, ImageWriter::PaperSize::Letter);
        const uint8_t a6[] = { 0x1B, 'D', ' ', 0 };
        iw.printBytes(a6, 4);
        const double y0 = iw.status().headY;
        const int cols = static_cast<int>(std::lround(8.0 * iw.status().cpi));
        feed(iw, std::string(static_cast<size_t>(cols + 1), 'H').c_str());
        assert(iw.status().headY > y0 && "ESC D SP NUL restores the line feed");
    }
    // Paper: a width drag leaves an A4's 11.69" alone, and says Custom until
    // a named format is picked again.
    {
        ImageWriter iw(144, ImageWriter::PaperSize::A4);
        const double len = iw.paperLengthIn();
        double cw = 0, cl = 0;
        iw.setPaperDimensions(9.0, len, &cw, &cl);
        assert(cw == 9.0 && cl == len && iw.paperLengthIn() == len &&
               "the length was re-snapped by a width change");
        assert(iw.paperIsCustom());
        iw.setPaperSize(ImageWriter::PaperSize::A4);
        assert(!iw.paperIsCustom() && iw.paperWidthIn() < 8.3 &&
               "re-picking the same named format must restore it");
    }
    std::printf("  ImageWriter residue: controls, double strike, carriage, paper: OK\n");
}

// The ImageWriter I where it is not a small ImageWriter II: [C] its own ROM
// (8510B-APL.bin, SHA-1 1602786a), hunt of 2026-12-30, sixth round.
void testImageWriterOne()
{
    const std::string E = "\x1b";
    struct Head {
        ImageWriter iw{144, ImageWriter::PaperSize::Letter};
        double x0 = 0;
        explicit Head(pom2::IwModel m = pom2::IwModel::ImageWriterI) { iw.setModel(m); x0 = x(); }
        void print(const std::string& s) { iw.printBytes(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }
        double x() const { return iw.status().headX; }
        double y() const { return iw.status().headY; }
        bool cells(double n) const { return std::fabs(x() - x0 - n / 12.0) < 1e-6; }   // Elite
    };
    {   // Custom characters ([B] manual Part I pp. 65-68).
        Head h;
        h.print(E + "-" + E + "IAG" + std::string(7, '\x7F') + "\x04");
        assert(h.cells(0) && inkPixels(h.iw.currentPage()) == 0 && "a load prints nothing");
        h.print(E + "'A");
        assert(inkPixels(h.iw.currentPage()) > 0 && h.cells(7.0 / 8.0));
    }
    {   // A command it does not have goes with its ESC: the rest prints. DEL is dropped.
        Head h;
        h.print(E + "H0144");
        assert(h.cells(4));
        h.print("\x7F");
        assert(h.cells(4) && "DEL printed");
    }
    {   // Graphics past the edge go on on the next line; the II drops them.
        Head h, two(pom2::IwModel::ImageWriterII);
        const std::string run = E + "N" + E + "G0700" + std::string(700, '\x7F');
        const double y0 = h.y(), y2 = two.y();
        h.print(run);
        two.print(run);
        assert(std::fabs(h.x() - h.x0 - 60.0 / 80.0) < 1e-6 && h.y() > y0);
        assert(std::fabs(two.x() - two.x0 - 8.0) < 1e-6 && two.y() == y2);
    }
    {   // On paper narrower than the 8-inch line the excess is dropped.
        Head h;
        h.iw.setPaperDimensions(7.0, 11.0);
        const double y0 = h.y();
        h.print(E + "N" + E + "G0640" + std::string(640, '\x7F'));
        assert(h.y() == y0);
    }
    {   // ESC L moves the head on an empty line, both ways, and only then.
        Head h;
        h.print(E + "L020\r" + E + "L000");
        assert(h.cells(0));
        h.print("X" + E + "L020");
        assert(h.cells(1));
    }
    {   // A faulty tab list clears every tab, and what follows it prints.
        Head h;
        h.print(E + "(010.\t");
        assert(h.cells(9));
        h.print("\r" + E + "(040,020.\t");
        assert(h.cells(0));
        std::string list;
        for (int i = 1; i <= 33; ++i) {
            char t[8];
            std::snprintf(t, sizeof t, "%03d%c", i, i == 33 ? '.' : ',');
            list += t;
        }
        h.print(E + "(" + list + "\t");
        assert(h.cells(4) && "the 33rd stop prints");
        h.print("\r" + E + "(010,020." + E + ")000.\t");
        assert(h.cells(0));
    }
    {   // ESC R with a control code does nothing.
        Head h;
        h.print("\n\n\n");
        const double y = h.y();
        h.print(E + "R003\f");
        assert(h.y() == y);
    }
    {   // GS sets the top of form, even when the load is refused.
        Head plain, set, refused;       // where a form feed goes tells the top of form
        plain.print("\n\n\n\f");
        set.print("\n\n\n" + E + "v\f");
        refused.print("\n\n\n\x1D" "zz\f");
        assert(plain.y() != set.y() && refused.y() == set.y());
    }
    {   // A bad digit ends a count and is eaten with the command.
        Head h;
        h.print(E + "G00z4AB");
        assert(h.cells(3) && "the rest prints");
        h.print("\r" + E + "L020\r" + E + "L0x" + "\r");
        assert(h.cells(0) && "ESC L goes to column 0");
        h.print("AB" + E + "V00z" + "\x8D");
        assert(h.cells(0) && "a refused ESC V leaves bit 7 as it was: $8D returns");
    }
    {   // ESC s n is kept for the next proportional pitch; a fixed one clears it.
        Head before, after, cleared, none;
        before.print(E + "s3" + E + "pXX");
        after.print(E + "p" + E + "s3XX");
        cleared.print(E + "s3" + E + "N" + E + "pXX");
        none.print(E + "pXX");
        assert(std::fabs(before.x() - after.x()) < 1e-9 && before.x() > none.x());
        assert(std::fabs(cleared.x() - none.x()) < 1e-9);
    }
    {   // CTRL-H overprints with the byte after it; a control code there is eaten.
        Head h;
        h.print("AB\bC");
        assert(h.cells(2));
        h.print("\b\bD");
        assert(h.cells(3));
        h.print("\b\x1b" "E");
        assert(h.cells(4));
    }
    {   // A second BOF and a line "E" are ordinary; a byte that is not RS is eaten.
        Head h, plain, bad;
        const std::string load = "\x1D" "A@@@E@C@C@@@A@";
        h.print(load + "\x1E\f");
        plain.print("\f");
        assert(h.y() != plain.y() && "the load stands");
        bad.print(load + "Z");
        assert(bad.cells(0));
        bad.print("\x1D" "5X");
        assert(bad.cells(1) && "one byte refuses the load");
    }
    const int widths[][2] = { {'G', 14}, {'H', 15}, {'M', 17}, {'W', 17}, {'_', 17} };
    for (const auto& w : widths) assert(pom2::iwrom::kIw1Prop[w[0] - 0x20].width == w[1]);
    std::printf("  ImageWriter I: custom characters, graphics, margin, tabs, widths: OK\n");
}

}  // namespace

int main()
{
    testImageWriterResidue();
    testImageWriterOne();
    return 0;
}
