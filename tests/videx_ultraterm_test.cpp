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

// videx_ultraterm — the Videx UltraTerm (VidexUltratermCard.h).
//
// Bus part, synthetic ROMs: $CnXX serves the slot's own copy, $C800-$CBFF
// the upper firmware, $CC00 VRAM or firmware by MCP bit 7, the 512-byte
// blocks picked by A2-A3 in Videoterm mode and the 256-byte pages by the MCP,
// reset (MCP 0, control 2 kept), the snapshot, and the picture's geometry
// and attributes.
//
// Firmware part: the real UltraTerm firmware (MAME a2ulttrm) in slot 3 of a
// ][+: PR#3 turns the card's picture on (MCP bit 6), and what BASIC prints
// is in VRAM where the CRTC shows it.

#include "M6502.h"
#include "Memory.h"
#include "VidexUltratermCard.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr int64_t kSecond = 1'022'727;

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    ++g_fail; } } while (0)

std::vector<uint8_t> slurp(const std::string& p)
{
    std::ifstream f(p, std::ios::binary);
    return { std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>() };
}

void testBus()
{
    VidexUltratermCard c(3);
    std::vector<uint8_t> fw(4096), ch(4096, 0);
    for (std::size_t i = 0; i < fw.size(); ++i) fw[i] = uint8_t(i >> 8);
    CHECK(!c.loadRoms(std::vector<uint8_t>(2048), ch));
    CHECK(c.loadRoms(fw, ch));

    CHECK(c.slotRomRead(0x10) == 0x03);            // slot 3's copy
    CHECK(c.expansionRomRead(0x000) == 0x08);       // $C800 = firmware $800
    CHECK(c.expansionRomRead(0x3FF) == 0x0B);

    // Videoterm mode: $C0n4 selects block 1; $CC00 is VRAM, mirrored per 512.
    c.deviceSelectRead(0x4);
    c.expansionRomWrite(0x400, 0xAB);
    CHECK(c.vram()[512] == 0xAB);
    CHECK(c.expansionRomRead(0x400) == 0xAB && c.expansionRomRead(0x5FF) == 0);
    CHECK(c.expansionRomRead(0x600) != 0xAB);       // $CE00: nothing drives the bus
    uint8_t seen = 0;
    CHECK(c.peekExpansionRom(0x5FF, seen) && !c.peekExpansionRom(0x600, seen));
    c.deviceSelectWrite(0xC, 0);                     // a write moves it too: block 3
    CHECK(c.windowBase() == 1536);
    // A0-A1 choose the register, A2-A3 only the block ([B] manual App. Y
    // § Y.1 and App. S): `STA $C0n6` is control 1, `STA $C0nF` control 2.
    c.deviceSelectWrite(0x6, VidexUltratermCard::kVidSel);
    CHECK(c.control1() == VidexUltratermCard::kVidSel && c.control2() == 0);
    CHECK(c.deviceSelectRead(0xE) == VidexUltratermCard::kVidSel);
    c.deviceSelectWrite(0x6, 0);
    CHECK(c.windowBase() == 512);                    // the block select still is
    c.deviceSelectWrite(0xF, 0x02);
    CHECK(c.control1() == 0 && c.control2() == 0x02);
    c.deviceSelectWrite(0x4, 14);                    // the 6845, by its mirror
    c.deviceSelectWrite(0x9, 0x12);
    CHECK(c.deviceSelectRead(0xD) == 0x12 && c.deviceSelectRead(0x1) == 0x12);

    // MCP bit 7: firmware over $CC00 for reads; writes still go to VRAM.
    c.deviceSelectWrite(2, VidexUltratermCard::kMemSel);
    CHECK(c.expansionRomRead(0x400) == 0x0C);
    c.expansionRomWrite(0x400, 0x5A);
    CHECK(c.vram()[0] == 0x5A);                      // MCP 0x80: Videoterm mode, block 0

    // 256-byte pages: MCP bit 4 + page 9; A2-A3 no longer move anything.
    c.deviceSelectWrite(2, VidexUltratermCard::kPages256 | 9);
    c.deviceSelectRead(0xC);
    CHECK(c.windowBase() == 9 * 256);
    c.expansionRomWrite(0x5FF, 0x77);                // $CDFF → page offset $FF
    CHECK(c.vram()[9 * 256 + 0xFF] == 0x77);
    CHECK(c.displayMask() == 0x0FFF);
    CHECK(c.deviceSelectRead(2) == (VidexUltratermCard::kPages256 | 9));
    CHECK(c.deviceSelectRead(6) == (VidexUltratermCard::kPages256 | 9));

    c.deviceSelectWrite(3, 0x21);
    c.deviceSelectWrite(2, 0);
    CHECK(c.ownsScreen(true, false) == false);
    c.deviceSelectWrite(2, VidexUltratermCard::kVidSel);
    CHECK(c.ownsScreen(false, false));
    c.onReset();
    CHECK(c.control1() == 0 && c.control2() == 0x21 && !c.ownsScreen(true, true));

    // Snapshot.
    c.deviceSelectWrite(2, VidexUltratermCard::kPages256 | 2);
    std::vector<uint8_t> blob;
    c.appendSnapshotState(blob);
    VidexUltratermCard d(3);
    d.loadSnapshotState(blob.data(), blob.size());
    CHECK(d.control1() == (VidexUltratermCard::kPages256 | 2) && d.vram()[9 * 256 + 0xFF] == 0x77);
}

// The video switch (U24) and the page latch (U11), [B] manual App. S.
void testVideoSwitchAndPageLatch()
{
    using C = VidexUltratermCard;
    const auto blobOf = [](const C& card) { std::vector<uint8_t> b; card.appendSnapshotState(b); return b; };
    C c(3);
    c.deviceSelectWrite(2, C::kPages256);            // Apple video
    const std::vector<uint8_t> plain = blobOf(c);
    CHECK(plain[4] == 1 && !c.ownsScreen(true, false));
    (void)c.expansionRomRead(0x400);                 // a read leaves it
    c.expansionRomWrite(0x100, 'A');                 // so does a write below the VRAM
    CHECK(!c.ownsScreen(true, false));
    c.expansionRomWrite(0x400, 'A');                 // a VRAM write sets it
    CHECK(c.ownsScreen(true, false) && c.control1() == C::kPages256);

    // Version 2 only while the switch and bit 6 differ; both round-trip.
    const std::vector<uint8_t> set = blobOf(c);
    CHECK(set[4] == 2 && set.size() == plain.size() + 1);
    C d(3);
    d.loadSnapshotState(set.data(), set.size());
    CHECK(d.ownsScreen(true, false) && blobOf(d) == set);
    d.loadSnapshotState(set.data(), set.size() - 1);  // short: refused whole
    CHECK(blobOf(d) == set);
    d.loadSnapshotState(plain.data(), plain.size());  // a 1.3.3 blob: bit 6
    CHECK(!d.ownsScreen(true, false) && blobOf(d) == plain);
    c.deviceSelectWrite(2, C::kPages256 | C::kVidSel);
    CHECK(blobOf(c)[4] == 1);
    d.loadSnapshotState(blobOf(c).data(), blobOf(c).size());
    CHECK(d.ownsScreen(true, false));

    c.deviceSelectWrite(2, 0);                       // a control-1 write reloads it
    CHECK(!c.ownsScreen(true, false));
    c.expansionRomWrite(0x400, 'A');
    c.deviceSelectRead(0xC);                         // block 3
    c.onReset();
    CHECK(!c.ownsScreen(true, false));               // RESET clears the switch
    {   // $CFFF, any card's firmware release, is no video write.
        const auto blob = blobOf(c);
        c.expansionRomWrite(0x7FF, 0xD3);
        c.expansionRomWrite(0x7E0, 0xD3);            // the release starts at $CFE0
        CHECK(!c.ownsScreen(true, false) && blobOf(c) == blob);
    }
    CHECK(c.windowBase() == 3 * 512);                // ... and not the latch
    c.deviceSelectWrite(2, C::kPages256 | 0x5);      // page 5: A9 = 0, A10 = 1
    c.onReset();
    CHECK(c.windowBase() == 2 * 512);
    c.onPowerCycle();
    CHECK(c.windowBase() == 0 && !c.ownsScreen(true, false));
}

// The HD6845S's INTERLACE-AND-VIDEO adjust (R8 bits 1-0 == 11): a character
// row is R9 + 2 rasters tall, not R9 + 1 (mc6845.cpp:81, :1213-1215 @ mame0289 — the
// datasheet's "when the total number of rasters is RN, RN-2 shall be
// programmed"). R8 was latched and read by nothing.
//
// The witness is the card's OWN FIRMWARE: [C] roms/videx_ultraterm_frm_b537.bin
// carries eight 16-byte CRTC tables at 0xF25..0xF95; the three
// non-interlaced ones (80x24, 96x24, 160x24) use R8 = 0 with R9 = 8 — the
// nine rasters a 9x9 glyph needs — and the five interlaced ones use R8 = 3
// with their own R9 (14, 11, 7, 14, 11) precisely because the chip adds 2. So
// the 80x48 table below asks for nine rasters and used to get eight: the
// ninth raster of every glyph on all 48 rows was never painted, and the
// picture came out 48 scanlines short.
void testInterlaceAndVideoRasterAdjust()
{
    VidexUltratermCard c(3);
    std::vector<uint8_t> fw(4096, 0), ch(4096, 0);
    ch[0x800 + 'A' * 16 + 0] = 0x80;   // raster 0
    ch[0x800 + 'A' * 16 + 8] = 0x80;   // raster 8 — only reachable with the adjust
    c.loadRoms(fw, ch);
    auto reg = [&](int r, uint8_t v) { c.deviceSelectWrite(0, uint8_t(r)); c.deviceSelectWrite(1, v); };
    // The firmware's 80x48 table, verbatim (offset 0xF75).
    reg(0, 122); reg(1, 80); reg(4, 57); reg(5, 1); reg(6, 48);
    reg(8, 3); reg(9, 7); reg(10, 0x20); reg(12, 0); reg(13, 0);
    CHECK(c.crtc().interlaceAndVideo());
    CHECK(c.crtc().rasterCount() == 9);
    CHECK(c.pictureHeight() == 48 * 9);          // 432, not 384

    c.deviceSelectWrite(2, VidexUltratermCard::kPages256);
    c.expansionRomWrite(0x400, 'A');
    const uint32_t lit = 0xFF00FF00u, dark = 0xFF000000u;
    std::vector<uint32_t> pic(std::size_t(c.pictureWidth()) * std::size_t(c.pictureHeight()), 0);
    c.paintPicture(pic.data(), lit, dark, 0, 1022727.0);
    const int w = c.pictureWidth();
    CHECK(pic[std::size_t(0 * w) + 0] != dark);   // raster 0 of row 0
    CHECK(pic[std::size_t(8 * w) + 0] != dark);   // raster 8 — the lost one
    CHECK(pic[std::size_t(9 * w) + 0] == dark);   // row 1 starts at y = 9

    // The cursor blink counts FIELDS (Hitachi HD6845S, U70 p. 454 Table 7,
    // "Blink 16 / 32 Field Period"), and in interlace sync & video a field
    // shows only half of each row's rasters (p. 456-457, Fig. 8, Table 9):
    // 58 × 9 / 2 + R5 1 + ½ = 262.5 lines at 17.43 MHz / 9 / 123 = 59.98 Hz,
    // the NTSC field rate — not MAME's 30.1 Hz two-field frame.
    {
        const double charHz = VidexUltratermCard::kLowClockHz / VidexUltratermCard::kCellWidth;
        const double field = c.crtc().fieldRateHz(charHz);
        const double frame = c.crtc().frameRateHz(charHz);
        CHECK(field > 59.9 && field < 60.05);
        CHECK(frame > 30.0 && frame < 30.2);
        // Fast blink (R10 = $40, 16-field period: 8 dark, 8 lit) on a cursor
        // over cell 0, rasters 0-8. Field 9.5 is lit; at the old 30.1 Hz
        // count it was frame ~4.7, dark.
        reg(10, 0x40); reg(11, 8); reg(14, 0); reg(15, 0);
        c.deviceSelectWrite(2, VidexUltratermCard::kPages256);   // low clock
        const auto at = [&](double f) { return uint64_t(f * 1022727.0 / field); };
        c.paintPicture(pic.data(), lit, dark, at(9.5), 1022727.0);
        CHECK(pic[std::size_t(1 * w) + 4] != dark);   // cursor block lit
        c.paintPicture(pic.data(), lit, dark, at(4.5), 1022727.0);
        CHECK(pic[std::size_t(1 * w) + 4] == dark);   // dark half of the period
        reg(10, 0x20);
    }

    // And a non-interlaced table is unchanged: R8 = 0 keeps R9 + 1.
    reg(8, 0); reg(9, 8); reg(6, 24);
    CHECK(!c.crtc().interlaceAndVideo());
    CHECK(c.crtc().rasterCount() == 9);
    CHECK(c.pictureHeight() == 24 * 9);
}

// Geometry and attributes: 160 × 24 cells of 9 × 1 rasters, one glyph whose
// raster 0 is $80 (the leftmost dot): a highlight char vs a lowlight one,
// and inverse.
void testPicture()
{
    VidexUltratermCard c(3);
    std::vector<uint8_t> fw(4096, 0), ch(4096, 0);
    ch[0x800 + 'A' * 16] = 0x80;
    c.loadRoms(fw, ch);
    auto reg = [&](int r, uint8_t v) { c.deviceSelectWrite(0, uint8_t(r)); c.deviceSelectWrite(1, v); };
    reg(1, 160); reg(6, 24); reg(9, 0); reg(10, 0x20);   // cursor off
    reg(12, 0); reg(13, 0);
    CHECK(c.pictureWidth() == 1440 && c.pictureHeight() == 24);
    c.deviceSelectWrite(2, VidexUltratermCard::kPages256);   // page 0 at $CC00
    c.expansionRomWrite(0x400, 'A');                          // lowlight
    c.expansionRomWrite(0x401, 'A' | 0x80);                   // bit 7: highlight
    c.deviceSelectWrite(3, 0x10);
    std::vector<uint32_t> pic(1440 * 24);
    const uint32_t lit = 0xFF00FF00u, dark = 0xFF000000u;
    c.paintPicture(pic.data(), lit, dark, 0, 1'022'727.0);
    CHECK(pic[0] == 0xFF00BF00u);                  // 3/4 of the lit green
    CHECK(pic[1] == dark);
    CHECK(pic[9] == lit);
    c.deviceSelectWrite(3, 0x02);                  // inverse for bit-7-clear chars
    c.paintPicture(pic.data(), lit, dark, 0, 1'022'727.0);
    CHECK(pic[0] == dark && pic[1] == 0xFF00BF00u);
    // Bit 7: the DIP switches as shipped — bit-7-clear characters normal,
    // bit-7-set ones inverse, both lowlight ([B] manual § 5.d p. 5-7). The low
    // bits of control 2 other than the character set no longer count.
    c.deviceSelectWrite(3, 0x80 | 0x13);
    c.paintPicture(pic.data(), lit, dark, 0, 1'022'727.0);
    CHECK(pic[0] == 0xFF00BF00u && pic[1] == dark);
    CHECK(pic[9] == dark && pic[10] == 0xFF00BF00u);
}

// The ninth dot (VidexUltratermCard.h): blank for a text glyph whose bit 0 is
// lit, bit 0 repeated for the line-drawing / graphics codes $00-$1F (with or
// without VRAM bit 7), inverted under the cursor. [B] UltraTerm manual App. Y
// § Y.5; MAME's every-glyph repeat painted 'A' joined to its neighbour.
void testNinthDot()
{
    VidexUltratermCard c(3);
    std::vector<uint8_t> fw(4096, 0), ch(4096, 0);
    ch[0x800 + 'A' * 16]  = 0x01;                  // text glyph, rightmost dot
    ch[0x800 + 0x11 * 16] = 0x01;                  // line-drawing code
    ch[0x800 + 0x12 * 16] = 0x00;                  // line-drawing, bit 0 dark
    c.loadRoms(fw, ch);
    auto reg = [&](int r, uint8_t v) { c.deviceSelectWrite(0, uint8_t(r)); c.deviceSelectWrite(1, v); };
    reg(1, 80); reg(6, 24); reg(9, 0); reg(10, 0x20);    // cursor off
    reg(12, 0); reg(13, 0); reg(14, 0); reg(15, 4);
    c.deviceSelectWrite(2, VidexUltratermCard::kPages256);
    c.deviceSelectWrite(3, 0x11);                   // highlight both halves
    c.expansionRomWrite(0x400, 'A');
    c.expansionRomWrite(0x401, 0x11);
    c.expansionRomWrite(0x402, 0x11 | 0x80);
    c.expansionRomWrite(0x403, 0x12);
    c.expansionRomWrite(0x404, 'A');                // the cursor goes here
    const int w = c.pictureWidth();
    CHECK(w == 720);
    std::vector<uint32_t> pic(std::size_t(w) * std::size_t(c.pictureHeight()));
    const uint32_t lit = 0xFF00FF00u, dark = 0xFF000000u;
    c.paintPicture(pic.data(), lit, dark, 0, 1'022'727.0);
    CHECK(pic[7] == lit && pic[8] == dark);         // 'A': eighth lit, ninth off
    CHECK(pic[9 + 7] == lit && pic[9 + 8] == lit);  // $11: repeated
    CHECK(pic[18 + 8] == lit);                      // $91: bit 7 does not matter
    CHECK(pic[27 + 7] == dark && pic[27 + 8] == dark);  // $12: repeats a dark dot
    CHECK(pic[36 + 8] == dark);
    reg(10, 0x00); reg(11, 0x00);                   // steady cursor, raster 0
    c.paintPicture(pic.data(), lit, dark, 0, 1'022'727.0);
    // The cursor inverts the cell, ninth dot included ([B] schematic).
    for (int j = 0; j < 9; ++j) CHECK(pic[std::size_t(36 + j)] == (j == 7 ? dark : lit));
    CHECK(pic[8] == dark);
    c.deviceSelectWrite(3, 0x03);                   // inverse: normal under the cursor
    c.paintPicture(pic.data(), lit, dark, 0, 1'022'727.0);
    for (int j = 0; j < 9; ++j) CHECK(pic[std::size_t(36 + j)] == (j == 7 ? lit : dark));
    CHECK(pic[7] == dark && pic[8] == lit);
    c.deviceSelectWrite(3, 0x11);
    // R8 "non-output" ([B] Hitachi HLN062 p. 168): $C0 the cursor, $30 all.
    reg(8, 0xC0);
    c.paintPicture(pic.data(), lit, dark, 0, 1'022'727.0);
    CHECK(pic[36] == dark && pic[36 + 7] == lit);
    reg(8, 0x30);
    c.paintPicture(pic.data(), lit, dark, 0, 1'022'727.0);
    for (uint32_t px : pic) if (px != dark) { CHECK(px == dark); break; }
    reg(8, 0x20);                                   // a skew, not "non-output"
    c.paintPicture(pic.data(), lit, dark, 0, 1'022'727.0);
    CHECK(pic[7] == lit);
}

uint16_t textRowBase(int row) { return uint16_t(0x0400 + (row % 8) * 0x80 + (row / 8) * 0x28); }

std::string cardText(const VidexUltratermCard& c)
{
    std::string out;
    const auto& crtc = c.crtc();
    uint16_t addr = crtc.startAddress();
    for (int r = 0; r < crtc.vertDisplayed(); ++r) {
        std::string line;
        for (int i = 0; i < crtc.horizDisplayed(); ++i) {
            const char ch = char(c.vram()[(addr + i) & c.displayMask()] & 0x7F);
            line.push_back(ch >= 0x20 && ch < 0x7F ? ch : ' ');
        }
        while (!line.empty() && line.back() == ' ') line.pop_back();
        out += line + "\n";
        addr = uint16_t(addr + crtc.horizDisplayed());
    }
    return out;
}

std::string findFirst(std::initializer_list<const char*> c)
{
    for (const char* p : c) if (fs::is_regular_file(p)) return p;
    return {};
}

// 0 = ran, 77 = media missing.
int testFirmware()
{
    const std::string rom = findFirst({ "roms/apple2p.rom" });
    const std::string fw  = findFirst({ VidexUltratermCard::kRomPath });
    const std::string ch  = findFirst({ VidexUltratermCard::kCharPath });
    if (rom.empty() || fw.empty() || ch.empty()) return 77;

    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    auto card = std::make_unique<VidexUltratermCard>(3);
    if (!mem.loadAppleIIRom(rom.c_str()) || !card->loadRoms(slurp(fw), slurp(ch))) {
        std::fprintf(stderr, "FAIL: machine setup\n");
        ++g_fail;
        return 0;
    }
    VidexUltratermCard* ut = card.get();
    mem.slotBus().plug(3, std::move(card));
    cpu.hardReset();
    mem.slotBus().reset();
    auto run = [&](int64_t cycles) { for (int64_t t = 0; t < cycles;) t += cpu.run(4096); };
    run(3 * kSecond);                         // no disk: the Autostart ends at BASIC
    mem.pasteText("PR#3\r");
    run(2 * kSecond);
    mem.pasteText("PRINT \"ULTRA\" + \"TERM\"\r");
    run(2 * kSecond);
    const std::string text = cardText(*ut);
    CHECK(ut->ownsScreen(true, false));
    CHECK(ut->crtc().horizDisplayed() == 80);
    CHECK(text.find("ULTRATERM") != std::string::npos);
    CHECK(ut->pictureWidth() == 720);
    // BASIC's INVERSE is drawn inverse: the firmware stores it with bit 7 set
    // and leaves the look to the DIP switches (control 2 = $84). The top-left
    // dot of an 'I' cell is dark in normal text, lit in inverse.
    mem.pasteText("HOME\rINVERSE:PRINT \"IIII\":NORMAL:PRINT \"IIII\"\r");
    run(3 * kSecond);
    {
        const auto& crtc = ut->crtc();
        const int w = ut->pictureWidth(), cols = crtc.horizDisplayed();
        std::vector<uint32_t> pic(std::size_t(w) * std::size_t(ut->pictureHeight()));
        ut->paintPicture(pic.data(), 0xFFFFFFFFu, 0xFF000000u, 0, 1'022'727.0);
        int inverse = -1, normal = -1;           // the two printed rows
        for (int r = 0; r < crtc.vertDisplayed(); ++r) {
            const auto cell = [&](int i) {
                return ut->vram()[(crtc.startAddress() + r * cols + i) & ut->displayMask()];
            };
            if (cell(0) == ('I' | 0x80) && cell(3) == ('I' | 0x80)) inverse = r;
            if (cell(0) == 'I' && cell(3) == 'I') normal = r;
        }
        CHECK(inverse >= 0 && normal == inverse + 1);
        if (inverse >= 0 && normal >= 0) {
            const auto topLeft = [&](int r) {
                return pic[std::size_t(r) * std::size_t(crtc.rasterCount()) * std::size_t(w)];
            };
            CHECK(topLeft(normal) == 0xFF000000u);
            CHECK(topLeft(inverse) != 0xFF000000u);
        }
    }
    if (const char* ppm = std::getenv("POM2_ULTRATERM_PPM")) {   // eyeball the glyphs
        const int w = ut->pictureWidth(), h = ut->pictureHeight();
        std::vector<uint32_t> pic(std::size_t(w) * std::size_t(h));
        ut->paintPicture(pic.data(), 0xFFFFFFFFu, 0xFF000000u, 0, 1'022'727.0);
        std::ofstream o(ppm, std::ios::binary);
        o << "P6\n" << w << " " << h << "\n255\n";
        for (uint32_t px : pic) { const char rgb[3] = { char(px), char(px >> 8), char(px >> 16) }; o.write(rgb, 3); }
    }
    if (g_fail || std::getenv("POM2_DUMP")) {
        std::fprintf(stderr, "MCP %02X C2 %02X R1 %d R6 %d R9 %d\n%s", ut->control1(),
                     ut->control2(), ut->crtc().horizDisplayed(), ut->crtc().vertDisplayed(),
                     ut->crtc().maxRaster(), text.c_str());
        for (int r = 0; r < 24; ++r) {
            std::string s;
            for (int c = 0; c < 40; ++c) {
                const char x = char(mem.memRead(uint16_t(textRowBase(r) + c)) & 0x7F);
                s.push_back(x >= 0x20 && x < 0x7F ? x : '.');
            }
            std::fprintf(stderr, "|%s|\n", s.c_str());
        }
    }
    return 0;
}

} // namespace

int main()
{
    testBus();
    testVideoSwitchAndPageLatch();
    testInterlaceAndVideoRasterAdjust();
    testPicture();
    testNinthDot();
    const int fw = testFirmware();
    if (g_fail) {
        std::fprintf(stderr, "videx_ultraterm: %d failure(s)\n", g_fail);
        return 1;
    }
    if (fw == 77) {
        std::printf("videx_ultraterm: SKIP firmware part — needs roms/apple2p.rom, "
                    "roms/videx_ultraterm_frm_b537.bin, roms/videx_ultraterm_chs_7859.bin\n");
        return 77;
    }
    std::printf("videx_ultraterm: PASS\n");
    return 0;
}
