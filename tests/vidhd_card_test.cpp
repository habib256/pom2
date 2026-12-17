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

// vidhd_card — the VidHD's Super Hi-Res on a //e (VidHDCard.h, DISPLAY-001).
// No ROM: a //e-mode Memory with the card in slot 3, driven only through the
// guest's own bus accesses.
//
//   1. detection: $C300-$C302 read $24 $EA $4C; $C0BX is the floating bus
//   2. STA $C029 #$C1 turns SHR on (the display publishes 640 × 400 whatever
//      TEXT says), #$00 turns it off, a bus reset clears NEWVIDEO; $C022,
//      $C034, $C035 latch; a READ of $C029 latches nothing; $C030 still
//      clicks the speaker when $C034 is written
//   3. pixels written into AUX through RAMWRT ($C005) render in 320 mode,
//      320 + colour fill, and 640 mode, at chosen coordinates, both through
//      paintPicture and through Apple2Display
//   4. the picture follows the RamWorks bank the CPU has selected
//   5. snapshot: every register round-trips; a foreign blob is ignored;
//      a v2 blob loads with the rest at power-on
//   6. (vidhd_card_test.cpp, below) the firmware's colour tables, the new
//      registers, the $C06E pause, NEWVIDEO bit 5, $C022 / $C034 along the
//      beam, the borders, the 640-mode palette quarters, the Control Panel

#include "Apple2Display.h"
#include "Memory.h"
#include "SlotBus.h"
#include "SlotCardFactory.h"
#include "VidHDCard.h"
#include "VidHDPreferences.h"
#include "VidexUltratermCard.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

namespace {

int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

constexpr int W = VidHDCard::kPictureWidth;
constexpr int H = VidHDCard::kPictureHeight;

// 0xAABBGGRR for a 4-bit RGB triple.
constexpr uint32_t rgb(unsigned r, unsigned g, unsigned b)
{
    return 0xFF000000u | ((b * 17u) << 16) | ((g * 17u) << 8) | (r * 17u);
}

// Write a byte into AUX the way a //e program does: RAMWRT on, STA, off.
void auxPoke(Memory& mem, uint16_t addr, uint8_t v)
{
    mem.memWrite(0xC005, 0);   // RAMWRT on
    mem.memWrite(addr, v);
    mem.memWrite(0xC004, 0);   // RAMWRT off
}

void setColor(Memory& mem, int palette, int index, unsigned r, unsigned g, unsigned b)
{
    const uint16_t a = static_cast<uint16_t>(0x9E00 + palette * 32 + index * 2);
    auxPoke(mem, a,     static_cast<uint8_t>((g << 4) | b));
    auxPoke(mem, a + 1, static_cast<uint8_t>(r));
}

uint32_t px(const std::vector<uint32_t>& p, int x, int y) { return p[static_cast<std::size_t>(y) * W + x]; }
// The first output row of SHR line `line` (five rows a line, the fifth the gap).
constexpr int row(int line) { return line * VidHDCard::kRowsPerLine; }

std::vector<uint32_t> paint(const VidHDCard& c)
{
    std::vector<uint32_t> p(static_cast<std::size_t>(W) * H, 0);
    c.paintPicture(p.data(), 0xFFFFFFFFu, 0xFF000000u, 0, 1.0e6);
    return p;
}

} // namespace

int main()
{
    // Keep the large machine and display fixtures off the stack. MSVC may
    // reserve space for fixtures in separate test blocks in the same frame.
    // Every supported physical slot, with a bus value that cannot be
    // mistaken for a hard-coded $FF. The card has no C800 ownership.
    {
        SlotBus bus;
        bus.setFloatingBusSource([] { return uint8_t{0xA5}; });
        for (int slot = 1; slot <= 7; ++slot) {
            auto card = std::make_unique<VidHDCard>(slot);
            auto* p = card.get();
            bus.plug(slot, std::move(card));
            const uint16_t page = static_cast<uint16_t>(0xC000 + slot * 0x100);
            expect(bus.slotRomRead(page) == 0x24 && bus.slotRomRead(page + 1) == 0xEA &&
                   bus.slotRomRead(page + 2) == 0x4C, "slot-relative VidHD signature");
            expect(bus.slotRomRead(page + 3) == 0xA5, "unclaimed ROM bytes float");
            expect(bus.deviceSelectRead(static_cast<uint16_t>(0xC080 + slot * 16)) == 0xA5,
                   "unclaimed device-select bytes float");
            expect(bus.getActiveExpansionSlot() == -1, "VidHD never claims C800");
            uint8_t value = 0;
            expect(p->peekSlotRom(0, value) && value == 0x24, "debugger sees the signature");
            expect(!p->peekSlotRom(3, value), "debugger leaves unimplemented ROM undecoded");
            bus.unplug(slot);
        }
    }
    const auto memStorage = std::make_unique<Memory>();
    auto& mem = *memStorage;
    mem.setIIEMode(true);
    pom2::SlotCardFactory factory;
    auto made = factory.create({ "vidhd", 3, true, pom2::SystemProfile::AppleIIe });
    expect(static_cast<bool>(made), "the factory builds a VidHD with no ROM");
    if (!made) { std::printf("vidhd_card: %d failure(s)\n", failures); return 1; }
    auto* card = static_cast<VidHDCard*>(made.card.get());
    mem.slotBus().plug(3, std::move(made.card));

    // ── 1. detection ────────────────────────────────────────────────────
    // AppleWin InitializeIO registers IORead as IOReadCx, not IOReadC0
    // (Memory.h RegisterIoHandler). On a //e, select external slot 3 ROM.
    mem.memWrite(0xC00B, 0);
    expect(mem.memRead(0xC300) == 0x24, "$Cn00 reads $24");
    expect(mem.memRead(0xC301) == 0xEA, "$Cn01 reads $EA");
    expect(mem.memRead(0xC302) == 0x4C, "$Cn02 reads $4C");
    expect(mem.slotBus().getActiveExpansionSlot() == -1,
           "VidHD detection does not claim C800 expansion ROM");
    expect(mem.memRead(0xC303) == mem.memRead(0xC403),
           "unimplemented slot ROM bytes return the floating bus");
    expect(mem.memRead(0xC0B0) == mem.memRead(0xC0C0) &&
           mem.memRead(0xC0B1) == mem.memRead(0xC0C1) &&
           mem.memRead(0xC0B2) == mem.memRead(0xC0C2),
           "device-select reads do not expose a false VidHD signature");
    expect(mem.memRead(0xC0B3) == mem.memRead(0xC0C3),
           "$C0n3 reads what an empty slot's $C0n3 reads (the floating bus)");

    // ── 2. registers off the motherboard bus ────────────────────────────
    expect(!card->shrEnabled() && !card->ownsScreen(true, false), "power-on: SHR off");
    (void)mem.memRead(0xC029);
    expect(card->newVideo() == 0, "a READ of $C029 latches nothing");
    mem.memWrite(0xC029, 0x41);
    expect(!card->shrEnabled(), "NEWVIDEO $41 (bit 7 clear): SHR off");
    mem.memWrite(0xC029, 0xC1);
    expect(card->newVideo() == 0xC1 && card->shrEnabled(), "STA $C029 #$C1: SHR on");
    expect(card->ownsScreen(true, false) && card->ownsScreen(false, true),
           "SHR owns the screen whatever TEXT / AN0 say");
    const uint64_t clicks = mem.getSpeakerToggleCount();
    mem.memWrite(0xC022, 0xF6);
    mem.memWrite(0xC034, 0x0B);
    mem.memWrite(0xC035, 0x08);
    expect(card->screenColor() == 0xF6 && card->borderColor() == 0x0B &&
           card->shadow() == 0x08, "$C022 / $C034 / $C035 latch the written byte");
    expect(mem.getSpeakerToggleCount() == clicks + 2,
           "$C034 / $C035 writes still click the speaker");
    mem.memWrite(0xC029, 0x00);
    expect(!card->shrEnabled(), "STA $C029 #$00: SHR off");
    mem.memWrite(0xC029, 0xC1);
    mem.slotBus().reset();
    expect(card->newVideo() == 0 && !card->shrEnabled(), "bus reset clears NEWVIDEO");
    expect(card->screenColor() == 0xF6, "reset leaves the other registers");

    // ── 3. pixels in aux, through the //e's own switches ────────────────
    // Line 10: 320 mode, palette 2. Line 11: 320 + fill, palette 2.
    // Line 12: 640 mode, palette 3.
    setColor(mem, 2, 0, 0, 0, 0);
    setColor(mem, 2, 1, 0xF, 0, 0);      // red
    setColor(mem, 2, 2, 0, 0xF, 0);      // green
    setColor(mem, 2, 5, 0x1, 0x2, 0x3);
    for (int i = 0; i < 16; ++i) setColor(mem, 3, i, i, 15 - i, 0x8);
    auxPoke(mem, 0x9D00 + 10, 0x02);
    auxPoke(mem, 0x9D00 + 11, 0x22);
    auxPoke(mem, 0x9D00 + 12, 0x83);
    const uint16_t l10 = 0x2000 + 10 * 160, l11 = 0x2000 + 11 * 160, l12 = 0x2000 + 12 * 160;
    auxPoke(mem, l10 + 0, 0x12);         // red, green
    auxPoke(mem, l10 + 7, 0x50);         // colour 5, colour 0
    auxPoke(mem, l11 + 0, 0x20);         // green, fill → green
    auxPoke(mem, l11 + 1, 0x01);         // fill → green, red
    auxPoke(mem, l11 + 2, 0x00);         // fill, fill → red, red
    auxPoke(mem, l12 + 3, 0x1B);         // 00 01 10 11 → 8+0, 12+1, 0+2, 4+3
    // Lines 13-14: fill mode from the first dot. The IIgs VGC starts a fill
    // line from a colour the SCB's low five bits choose (MAME apple2video.cpp
    // `fillmode_init[scb & 0x1f]`, John Brooks's hardware test): entry 2 for
    // palette 0 (SCB bit 4 clear), entry n for palette n — not entry 0.
    setColor(mem, 0, 0, 0, 0, 0);
    setColor(mem, 0, 2, 0, 0, 0xF);      // palette 0 entry 2: blue
    auxPoke(mem, 0x9D00 + 13, 0x20);     // fill, palette 0
    auxPoke(mem, 0x9D00 + 14, 0x23);     // fill, palette 3
    const uint16_t l13 = 0x2000 + 13 * 160, l14 = 0x2000 + 14 * 160;
    auxPoke(mem, l13, 0x00); auxPoke(mem, l13 + 1, 0x00);
    auxPoke(mem, l14, 0x00); auxPoke(mem, l14 + 1, 0x00);
    expect(mem.peekMainRam(l10) == 0 && mem.auxData()[l10] == 0x12,
           "the pixel bytes went to aux, not main");
    mem.memWrite(0xC029, 0xC1);
    {
        const auto p = paint(*card);
        // 320: byte 0 = dots 0-1 → x 0-3; each dot two pixels wide.
        expect(px(p, 0, row(10)) == rgb(15, 0, 0) && px(p, 1, row(10)) == rgb(15, 0, 0),
               "320: high nibble first, doubled (red at x 0-1)");
        expect(px(p, 2, row(10)) == rgb(0, 15, 0) && px(p, 3, row(10)) == rgb(0, 15, 0),
               "320: low nibble second (green at x 2-3)");
        expect(px(p, 28, row(10)) == rgb(1, 2, 3) && px(p, 30, row(10)) == rgb(0, 0, 0),
               "320: byte 7 at x 28-31, colour 5 then colour 0");
        expect(px(p, 0, row(10) + 3) == px(p, 0, row(10)) && px(p, 2, row(10) + 1) == px(p, 2, row(10)),
               "each SHR line is painted on five output rows");
        // The fifth is the scan-line gap: Light (the card's default) = 75 %
        // (VidHDPreferences.h), c − c/4 as the firmware's DrawVideo.
        expect(px(p, 0, row(10) + 4) == (0xFF000000u | 0xC0u),
               "the gap row at Light is the line at three quarters");
        // 320 + fill.
        expect(px(p, 0, row(11)) == rgb(0, 15, 0) && px(p, 2, row(11)) == rgb(0, 15, 0) &&
               px(p, 4, row(11)) == rgb(0, 15, 0), "fill: index 0 repeats green");
        expect(px(p, 6, row(11)) == rgb(15, 0, 0) && px(p, 8, row(11)) == rgb(15, 0, 0) &&
               px(p, 10, row(11)) == rgb(15, 0, 0), "fill: red, then index 0 repeats red");
        // 640: byte 3 → x 12-15, palette offsets 8, 12, 0, 4.
        const auto c3 = [](int i) { return rgb(static_cast<unsigned>(i), static_cast<unsigned>(15 - i), 8); };
        expect(px(p, 12, row(12)) == c3(8 + 0), "640: dot 0 from palette entry 8 + 0");
        expect(px(p, 13, row(12)) == c3(12 + 1), "640: dot 1 from palette entry 12 + 1");
        expect(px(p, 14, row(12)) == c3(0 + 2), "640: dot 2 from palette entry 0 + 2");
        expect(px(p, 15, row(12)) == c3(4 + 3), "640: dot 3 from palette entry 4 + 3");
        expect(px(p, 15, row(12) + 2) == c3(7), "640: five rows a line too");
        expect(px(p, 0, row(13)) == rgb(0, 0, 15) && px(p, 6, row(13)) == rgb(0, 0, 15),
               "fill from the line start, palette 0: entry 2 (fillmode_init)");
        expect(px(p, 0, row(14)) == c3(3), "fill from the line start, palette 3: entry 3");
    }

    // ── Through Apple2Display ───────────────────────────────────────────
    {
        const auto dispStorage = std::make_unique<Apple2Display>();
        auto& disp = *dispStorage;
        disp.setCardVideoSource(card);
        mem.memWrite(0xC029, 0x00);
        mem.memWrite(0xC051, 0);   // TEXT
        disp.render(mem);
        expect(disp.width() == 280 && !disp.showingCardPicture(),
               "SHR off: the Apple's picture");

        // IIgs text colours on the Apple's own text (the firmware's table):
        // $C022 = $D6 is yellow text on medium blue. A normal space is all
        // background, an inverse space all text colour. The change alone —
        // no video RAM, no soft switch — must repaint.
        mem.memWrite(0x0400, 0xA0);            // normal space, column 0
        mem.memWrite(0x0401, 0x20);            // inverse space, column 1
        mem.memWrite(0xC022, 0xD6);
        disp.render(mem);
        expect(disp.pixels()[0] == VidHDCard::iigsColour(0x6),
               "$C022 low nibble: the text background (medium blue)");
        expect(disp.pixels()[7 + 1] == VidHDCard::iigsColour(0xD),
               "$C022 high nibble: the text colour (yellow)");
        expect(VidHDCard::iigsColour(0x6) == 0xFFFF2121u,
               "medium blue is the firmware's $909F: 21 21 FF");
        mem.memWrite(0xC022, 0xF0);            // the default: plain text again
        disp.render(mem);
        expect(disp.pixels()[0] == 0xFF000000u, "$F0: white on black, untouched");
        // The composite mixed screen paints its four text rows apart from
        // the demodulated graphics (patchMixedTextBand); they used to skip
        // the tint, so the same text was coloured in TEXT and white in MIXED.
        {
            const auto compStorage = std::make_unique<Apple2Display>();
            auto& comp = *compStorage;
            comp.setCardVideoSource(card);
            comp.setHiResMode(Apple2Display::HiResMode::ColorCompositeOECpu);
            mem.memWrite(0xC022, 0xD6);
            mem.memWrite(0x0650, 0x20);        // inverse space, row 20 col 0
            mem.memWrite(0xC050, 0);           // graphics
            mem.memWrite(0xC053, 0);           // mixed
            mem.memWrite(0xC057, 0);           // hi-res
            comp.render(mem);
            const uint32_t* px = comp.pixels();
            expect(comp.width() == 560 &&
                   px[static_cast<size_t>(161) * 560 + 3] == VidHDCard::iigsColour(0xD),
                   "composite MIXED: the text rows carry the $C022 text colour");
            mem.memWrite(0xC051, 0);           // TEXT again
            mem.memWrite(0xC052, 0);
            mem.memWrite(0xC056, 0);
        }
        mem.memWrite(0xC022, 0xF6);            // back to what section 2 left

        // BORDERCOLOR, low nibble, in the same sixteen colours; black (the
        // power-on value) is no border at all.
        const uint8_t border = card->borderColor();
        mem.memWrite(0xC034, 0x06);
        disp.render(mem);
        expect(disp.cardBorderColour() == VidHDCard::iigsColour(0x6),
               "$C034 low nibble: the border colour");
        mem.memWrite(0xC034, 0x00);
        disp.render(mem);
        expect(disp.cardBorderColour() == 0, "$C034 = 0: no border");
        mem.memWrite(0xC034, border);

        mem.memWrite(0xC029, 0xC1);
        disp.render(mem);
        expect(disp.showingCardPicture() && disp.width() == W && disp.height() == H,
               "SHR on: the display publishes the card's 640x400");
        expect(disp.pixels()[row(10) * W + 2] == rgb(0, 15, 0),
               "the published picture is the card's (green at x 2, line 10)");
        expect(!disp.signalProduced(), "no composite signal for an SHR frame");
        mem.memWrite(0xC050, 0);   // graphics: SHR keeps the screen
        disp.render(mem);
        expect(disp.showingCardPicture(), "SHR keeps the screen in graphics mode too");
        mem.memWrite(0xC029, 0x01);
        disp.render(mem);
        expect(disp.width() == 280 && !disp.showingCardPicture(),
               "NEWVIDEO cleared: back to the Apple's picture");
        // "Card video" (a monitor cabled to the card alone): with SHR off the
        // card's HDMI carries the Apple's modes, never aux RAM read as SHR
        // (bug hunt 2026-12-17). Aux $2000 still holds the pattern above.
        disp.setCardMonitor(Apple2Display::CardMonitor::Card);
        expect(!card->hasOwnPictureNow(), "SHR off: no picture of the card's own");
        disp.render(mem);
        expect(!disp.showingCardPicture() && disp.width() != W,
               "Card video, NEWVIDEO bit 7 clear: the Apple's modes, not aux RAM as SHR");
        mem.memWrite(0xC029, 0xC1);
        disp.render(mem);
        expect(card->hasOwnPictureNow() && disp.showingCardPicture() && disp.width() == W,
               "Card video, NEWVIDEO bit 7 set: the card's Super Hi-Res");
        mem.memWrite(0xC029, 0x01);
        disp.setCardMonitor(Apple2Display::CardMonitor::Auto);
        disp.setCardVideoSource(nullptr);
    }

    // ── 3b. $C022 on a beam-raced line ─────────────────────────────────
    // A mid-line PAGE2 split sends that scanline's column segments down the
    // 280-wide clipped painter, which never ran the text tint: the split
    // line came out white on black between two tinted bands (bug hunt
    // 2026-11-01). Both pages hold normal spaces, so every dot of line 40
    // is text background whichever page a segment reads.
    {
        const auto bmStorage = std::make_unique<Memory>();
        auto& bm = *bmStorage;
        bm.setIIEMode(true);
        auto vc = std::make_unique<VidHDCard>(3);
        auto* v = vc.get();
        bm.slotBus().plug(3, std::move(vc));
        for (uint16_t a = 0x0400; a < 0x0C00; ++a) bm.memWrite(a, 0xA0);
        bm.memWrite(0xC051, 0);                       // TEXT
        bm.memWrite(0xC054, 0);                       // page 1
        bm.memWrite(0xC022, 0xD6);                    // yellow on medium blue
        const auto dispStorage = std::make_unique<Apple2Display>();
        auto& disp = *dispStorage;
        disp.setCardVideoSource(v);
        bm.setCycleCounter(0);
        bm.beginVideoEventFrame();
        bm.setCycleCounter(40 * 65 + 44);             // line 40, byte column 20
        bm.memRead(0xC055);
        bm.setCycleCounter(40 * 65 + 54);             // byte column 30
        bm.memRead(0xC054);
        disp.render(bm);
        const uint32_t bg = VidHDCard::iigsColour(0x6);
        const uint32_t* p = disp.pixels();
        const int w = disp.width();
        expect(p[static_cast<size_t>(30) * w + 10] == bg, "an unsplit line wears $C022");
        expect(p[static_cast<size_t>(40) * w + 10] == bg &&
               p[static_cast<size_t>(40) * w + 160] == bg &&
               p[static_cast<size_t>(40) * w + 250] == bg,
               "every segment of a split line wears $C022");
    }

    // ── 4. RamWorks: the CPU's selected aux bank ────────────────────────
    {
        const auto rwStorage = std::make_unique<Memory>();
        auto& rw = *rwStorage;
        rw.setIIEMode(true);
        rw.setRamWorksBanks(4);
        auto c = std::make_unique<VidHDCard>(2);
        auto* vh = c.get();
        rw.slotBus().plug(2, std::move(c));
        auxPoke(rw, 0x9E00 + 2, 0x0F);    // bank 0: palette 0 entry 1 = blue
        auxPoke(rw, 0x9E00 + 3, 0x00);
        auxPoke(rw, 0x2000, 0x11);
        rw.memWrite(0xC073, 1);           // RamWorks bank 1
        auxPoke(rw, 0x9E00 + 2, 0x00);    // bank 1: entry 1 = red
        auxPoke(rw, 0x9E00 + 3, 0x0F);
        auxPoke(rw, 0x2000, 0x11);
        rw.memWrite(0xC029, 0xC1);
        expect(px(paint(*vh), 0, 0) == rgb(15, 0, 0), "RamWorks bank 1 selected: its SHR");
        rw.memWrite(0xC073, 0);
        expect(px(paint(*vh), 0, 0) == rgb(0, 0, 15), "RamWorks bank 0 selected: its SHR");
    }

    // ── 5. snapshot ─────────────────────────────────────────────────────
    {
        mem.memWrite(0xC029, 0xE1);
        mem.memWrite(0xC022, 0x1E);
        mem.memWrite(0xC034, 0x05);
        mem.memWrite(0xC035, 0x0C);
        std::vector<uint8_t> blob;
        card->appendSnapshotState(blob);
        VidHDCard fresh(3);
        fresh.loadSnapshotState(blob.data(), blob.size());
        expect(fresh.newVideo() == 0xE1 && fresh.screenColor() == 0x1E &&
               fresh.borderColor() == 0x05 && fresh.shadow() == 0x0C,
               "the four IIgs registers round-trip");
        std::vector<uint8_t> again;
        fresh.appendSnapshotState(again);
        expect(again == blob, "save -> load -> save reproduces the blob");
        const std::vector<uint8_t> foreign(16, 0xAB);
        fresh.loadSnapshotState(foreign.data(), foreign.size());
        expect(fresh.newVideo() == 0xE1, "a foreign blob is ignored");
        fresh.loadSnapshotState(blob.data(), blob.size() - 1);
        expect(fresh.newVideo() == 0xE1, "a short blob is ignored");

        // A v0.9.7 blob (version 1): $C022 powered up at 0 there and was
        // never painted, so an untouched one saved 0. Read as the IIgs's
        // $F0, or the restored text is black on black.
        std::vector<uint8_t> v1 = blob;
        v1[4] = 1; v1[5] = 0x00;
        VidHDCard old(3);
        old.loadSnapshotState(v1.data(), v1.size());
        uint32_t fg = 0, bg = 0;
        expect(old.screenColor() == 0xF0 && !old.textColours(fg, bg),
               "a v1 blob's untouched $C022 is plain text");
        expect(old.newVideo() == 0xE1, "…and the rest of the v1 blob still loads");
        v1[5] = 0x1E;
        old.loadSnapshotState(v1.data(), v1.size());
        expect(old.screenColor() == 0x1E, "a v1 blob's written $C022 is kept");
    }

    // ── 6. the firmware's colour tables ────────────────────────────────
    // [C] VidHD firmware 1.15 `ColorIndex_ColorTable_GS` (file offset
    // 0x164f8), widened from ARGB1555 by bit replication: the hex below is
    // the table read with that rule.
    {
        static constexpr uint32_t kRgb[18] = {
            0x000000, 0xDE0031, 0x00009C, 0xDE21DE, 0x007321, 0x525252, 0x2121FF, 0x63ADFF, 0x8C5200,
            0xFF6300, 0xADADAD, 0xFF9C8C, 0x10DE00, 0xFFFF00, 0x42FF9C, 0xFFFFFF, 0x29FF00, 0xFFAD00,
        };
        static constexpr uint32_t kGrey[18] = {
            0x00, 0x4A, 0x10, 0x6B, 0x4A, 0x52, 0x39, 0x9C, 0x5A, 0x84, 0xAD, 0xB5, 0x84, 0xDE, 0xBD, 0xFF, 0xA5, 0xB5,
        };
        bool rgbOk = true, greyOk = true;
        for (int i = 0; i < 18; ++i) {
            const uint32_t c = kRgb[i];
            const uint32_t abgr = 0xFF000000u | ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
            rgbOk = rgbOk && VidHDCard::colourTable(i) == abgr;
            const uint32_t g = kGrey[i];
            greyOk = greyOk && VidHDCard::colourTable(i, true) == (0xFF000000u | (g << 16) | (g << 8) | g);
        }
        expect(rgbOk, "the eighteen colours are the firmware's ColorIndex_ColorTable_GS");
        expect(greyOk, "the grey twin is the firmware's ColorIndex_ColorTable_GS_GRAY");
        expect(VidHDCard::iigsLoResPalette()[13] == VidHDCard::colourTable(13),
               "the IIGS lo-res palette is the same sixteen");
    }

    // ── 7. the other registers, write-only, the motherboard untouched ──
    {
        const auto mStorage = std::make_unique<Memory>();
        auto& m = *mStorage;
        m.setIIEMode(true);
        auto vc = std::make_unique<VidHDCard>(3);
        auto* v = vc.get();
        m.slotBus().plug(3, std::move(vc));
        (void)m.memRead(0xC021); (void)m.memRead(0xC02B); (void)m.memRead(0xC068); (void)m.memRead(0xC06E);
        expect(v->monoColor() == 0 && v->langSel() == 0 && v->stateReg() == 0 && v->pauseMask() == 1,
               "reads latch nothing; $C06E powers up at $01");
        m.memWrite(0xC021, 0x80);
        m.memWrite(0xC02B, 0x48);
        m.memWrite(0xC068, 0x0C);
        expect(v->monoColor() == 0x80 && v->langSel() == 0x48 && v->stateReg() == 0x0C,
               "$C021 / $C02B / $C068 latch the written byte");
        // The //e's own meaning: $C06x stores do nothing, reads are the game
        // port (button 0 at $C061 reads as before).
        const uint8_t pb0 = static_cast<uint8_t>(m.memRead(0xC061) & 0x80);
        m.memWrite(0xC061, 0xFF);
        expect(static_cast<uint8_t>(m.memRead(0xC061) & 0x80) == pb0, "a $C06x store changes no input");
        // [C] firmware 1.15: $C021 bit 7 is the "Hi-Res and DHGR"
        // monochrome flag, not grey: the text keeps its colour, HGR and
        // DHGR go mono, the IIGS mode's lo-res leaves the colour table.
        uint32_t fg = 0, bg = 0;
        m.memWrite(0xC022, 0xD6);
        expect(v->textColours(fg, bg) && fg == VidHDCard::colourTable(13),
               "MONOCOLOR bit 7: the text stays in colour");
        {
            pom2::vidhd::Preferences iigs;
            iigs.videoMode = pom2::vidhd::VideoMode::Iigs;
            v->setPreferences(iigs);
            const auto r = v->appleModeRules();
            expect(r.monoHiRes && r.monoDouble && !r.grey && r.loResPalette == nullptr,
                   "MONOCOLOR bit 7: HGR and DHGR mono, no grey, IIGS lo-res off the table");
        }
        m.memWrite(0xC021, 0x00);
        {
            const auto r = v->appleModeRules();
            expect(!r.monoHiRes && !r.monoDouble && r.loResPalette == VidHDCard::iigsLoResPalette(),
                   "...and back in colour");
        }
        v->setPreferences({});
        {
            pom2::vidhd::Preferences bw;
            bw.videoMode = pom2::vidhd::VideoMode::HdtvBw;
            v->setPreferences(bw);
            expect(v->textColours(fg, bg) && fg == VidHDCard::colourTable(13, true),
                   "HDTV Black & White: the text in the card's grey");
            v->setPreferences({});
        }
        m.memWrite(0xC029, 0x81);
        expect(v->shrEnabled(), "NEWVIDEO $81: SHR on (bit 7 alone, the IIgs rule)");
        m.memWrite(0xC029, 0x41);
        expect(!v->shrEnabled(), "NEWVIDEO $41: SHR off");

        // ── 8. the $C06E pause ─────────────────────────────────────────
        m.memWrite(0xC06E, 0x08);   // bit 0 clear: ignored
        expect(v->pauseMask() == 0x01 && !v->paused(), "a $C06E store with bit 0 clear is ignored");
        m.memWrite(0xC06E, 0x11);   // slot 4's bit: another card
        expect(!v->paused(), "another slot's bit does not pause this card");
        m.memWrite(0xC06E, 0x09);   // slot 3
        expect(v->paused(), "bit 3 + bit 0: the slot-3 card pauses");
        m.memWrite(0xC022, 0x1E);
        m.memWrite(0xC029, 0xC1);
        expect(v->screenColor() == 0xD6 && !v->shrEnabled(), "a paused card ignores its registers");
        m.memWrite(0xC06E, 0x01);
        expect(!v->paused(), "$01 resumes");
        m.memWrite(0xC029, 0xC1);
        m.memWrite(0xC06E, 0x09);
        v->onReset();
        expect(v->shrEnabled(), "a paused card ignores RESET too");
        m.memWrite(0xC06E, 0x01);
        v->onReset();
        expect(!v->shrEnabled(), "...and an awake one drops Super Hi-Res");
        m.memWrite(0xC022, 0xF0);
        expect(v->screenColor() == 0xF0, "...and the registers latch again");

        // The display holds the last frame while the card is paused.
        for (uint16_t a = 0x0400; a < 0x0800; ++a) m.memWrite(a, 0xA0);
        m.memWrite(0xC051, 0);
        const auto dStorage = std::make_unique<Apple2Display>();
        auto& d = *dStorage;
        d.setCardVideoSource(v);
        d.render(m);
        const std::vector<uint32_t> before(d.pixels(), d.pixels() + d.width() * d.height());
        m.memWrite(0xC06E, 0x09);
        m.memWrite(0x0400, 0x20);                 // an inverse space at column 0
        d.render(m);
        expect(std::equal(before.begin(), before.end(), d.pixels()), "paused: the picture is frozen");
        m.memWrite(0xC06E, 0x01);
        d.render(m);
        expect(d.pixels()[0] == 0xFFFFFFFFu, "resumed: the picture follows RAM again");
        // A session saved while paused: the rebuilt card is a new source, and
        // its first frame is painted instead of the previous machine's.
        m.memWrite(0xC06E, 0x09);
        m.memWrite(0x0400, 0xA0);
        d.setCardVideoSource(nullptr);
        d.render(m);
        m.memWrite(0x0400, 0x20);
        d.setCardVideoSource(v);
        d.render(m);
        expect(d.pixels()[0] == 0xFFFFFFFFu, "paused from the start: the first frame is painted");
        m.memWrite(0x0400, 0xA0);
        d.render(m);
        expect(d.pixels()[0] == 0xFFFFFFFFu, "...then held");
        // The same session loaded in place: the card object stays, and its
        // picture is another machine's all the same.
        std::vector<uint8_t> paused;
        v->appendSnapshotState(paused);
        v->loadSnapshotState(paused.data(), paused.size());
        d.render(m);
        const uint32_t loaded = d.pixels()[0];
        expect(loaded != 0xFFFFFFFFu, "paused, loaded in place: its own picture is painted");
        m.memWrite(0x0400, 0x20);
        d.render(m);
        expect(d.pixels()[0] == loaded, "...then held");
        d.setCardVideoSource(nullptr);
    }

    // ── 9. NEWVIDEO bit 5 and the Monochrome preference: DHGR in B&W ────
    {
        const auto mStorage = std::make_unique<Memory>();
        auto& m = *mStorage;
        m.setIIEMode(true);
        auto vc = std::make_unique<VidHDCard>(2);
        auto* v = vc.get();
        m.slotBus().plug(2, std::move(vc));
        // DHGR: TEXT off, HIRES, 80COL, AN3 off ($C05E); a pattern that is
        // coloured in every composite mode.
        m.memWrite(0xC050, 0); m.memWrite(0xC057, 0); m.memWrite(0xC00D, 0); m.memWrite(0xC05E, 0);
        for (uint16_t a = 0x2000; a < 0x4000; ++a) { m.memWrite(a, 0x33); auxPoke(m, a, 0x66); }
        const auto dStorage = std::make_unique<Apple2Display>();
        auto& d = *dStorage;
        d.setHiResMode(Apple2Display::HiResMode::ColorNTSC);
        d.setCardVideoSource(v);
        const auto onlyBw = [&d]() {
            for (int i = 0; i < d.width() * d.height(); ++i) {
                const uint32_t c = d.pixels()[i] & 0xFFFFFFu;
                if (c != 0 && c != 0xFFFFFFu) return false;
            }
            return true;
        };
        d.render(m);
        expect(!onlyBw(), "DHGR in colour without bit 5");
        m.memWrite(0xC029, 0x21);
        d.render(m);
        expect(d.width() == 560 && onlyBw(), "NEWVIDEO bit 5: DHGR in white on black, 560 dots");
        expect(d.getHiResMode() == Apple2Display::HiResMode::ColorNTSC, "the user's mode is left as it was");
        m.memWrite(0xC029, 0x01);
        pom2::vidhd::Preferences prefs;
        prefs.monochrome = pom2::vidhd::Monochrome::Dhgr;
        v->setPreferences(prefs);
        d.render(m);
        expect(onlyBw(), "Monochrome: DHGR — the same switch from the panel");
        // HGR stays in colour under "DHGR", not under "Hi-Res and DHGR".
        m.memWrite(0xC05F, 0);
        d.render(m);
        expect(!onlyBw(), "HGR stays in colour under Monochrome: DHGR");
        prefs.monochrome = pom2::vidhd::Monochrome::HiResAndDhgr;
        v->setPreferences(prefs);
        d.render(m);
        expect(onlyBw(), "Monochrome: Hi-Res and DHGR takes HGR too");
        // HDTV Black & White: every graphics mode white on black.
        prefs = {};
        prefs.videoMode = pom2::vidhd::VideoMode::HdtvBw;
        v->setPreferences(prefs);
        d.render(m);
        expect(onlyBw(), "HDTV Black & White: graphics in white on black");
        // IIGS: lo-res in the card's IIgs colours, in a colour-table mode.
        prefs.videoMode = pom2::vidhd::VideoMode::Iigs;
        v->setPreferences(prefs);
        m.memWrite(0xC056, 0);                   // lo-res
        m.memWrite(0xC00C, 0);                   // 40 columns: plain GR
        for (uint16_t a = 0x0400; a < 0x0800; ++a) m.memWrite(a, 0x11);
        d.setHiResMode(Apple2Display::HiResMode::ColorCompositeOECpu);
        d.render(m);
        const uint32_t c0 = d.pixels()[0];
        expect(c0 == VidHDCard::colourTable(1), "IIGS: lo-res colour 1 is the card's deep red");
        expect(d.getHiResMode() == Apple2Display::HiResMode::ColorCompositeOECpu,
               "...and the user's mode is left as it was");
        d.setCardVideoSource(nullptr);
        d.render(m);
        expect(d.pixels()[0] != VidHDCard::colourTable(1) || d.width() != 280,
               "without the card the frame is the user's mode again");
    }

    // ── 10. $C022 / $C034 along the beam: three bands ────────────────────
    {
        const auto mStorage = std::make_unique<Memory>();
        auto& m = *mStorage;
        m.setIIEMode(true);
        auto vc = std::make_unique<VidHDCard>(3);
        auto* v = vc.get();
        m.slotBus().plug(3, std::move(vc));
        for (uint16_t a = 0x0400; a < 0x0800; ++a) m.memWrite(a, 0xA0);   // spaces
        m.memWrite(0xC051, 0);
        m.setCycleCounter(0);
        m.beginVideoEventFrame();
        m.memWrite(0xC022, 0xF6);                 // background medium blue from the top
        m.memWrite(0xC034, 0x01);
        m.setCycleCounter(50 * 65 + 40);          // inside line 50: from line 51
        m.memWrite(0xC022, 0xF1);                 // deep red
        m.memWrite(0xC034, 0x02);
        m.setCycleCounter(120 * 65 + 10);         // HBL of line 120: line 120
        m.memWrite(0xC022, 0xFC);                 // light green
        m.memWrite(0xC034, 0x0C);
        const auto dStorage = std::make_unique<Apple2Display>();
        auto& d = *dStorage;
        d.setCardVideoSource(v);
        d.render(m);
        const int w = d.width();
        const auto at = [&](int y) { return d.pixels()[static_cast<std::size_t>(y) * w + 3]; };
        expect(at(10) == VidHDCard::colourTable(6) && at(50) == VidHDCard::colourTable(6),
               "band 1 (lines 0-50): the first $C022");
        expect(at(51) == VidHDCard::colourTable(1) && at(119) == VidHDCard::colourTable(1),
               "band 2 (lines 51-119): the store inside line 50");
        expect(at(120) == VidHDCard::colourTable(12) && at(191) == VidHDCard::colourTable(12),
               "band 3 (lines 120-191): the store in line 120's blanking");
        const auto rows = d.cardBorderRows();
        expect(rows.any && rows.rows == 192, "the border is published line by line");
        expect(rows.line[10] == VidHDCard::colourTable(1) && rows.line[60] == VidHDCard::colourTable(2) &&
               rows.line[150] == VidHDCard::colourTable(12), "...in the same three bands");
        expect(rows.top == VidHDCard::colourTable(1) && rows.bottom == VidHDCard::colourTable(12),
               "top and bottom: the first and the last line's colour");
        // The monitor on the Apple's own video shows neither.
        d.setCardMonitor(Apple2Display::CardMonitor::Apple);
        d.render(m);
        expect(at(10) != VidHDCard::colourTable(6) && !d.cardBorderRows().any && d.cardBorderNow() == 0,
               "Card Monitor on Apple video: no colour of the card's");
        d.setCardMonitor(Apple2Display::CardMonitor::Auto);
        d.render(m);
        v->setPanelBorder(9);
        uint32_t fg = 0, bg = 0;
        expect(v->textColoursAt(0, 10, fg, bg) && bg == VidHDCard::colourTable(6),
               "changing the panel border preserves the guest's text bands");
        m.setCycleCounter(140 * 65);
        m.memWrite(0xC034, 2);
        v->setPanelBackground(3);
        expect(v->borderColourAt(0, 10) == VidHDCard::colourTable(9) &&
               v->borderColourAt(0, 150) == VidHDCard::colourTable(2),
               "changing the panel background preserves the guest's border bands");
        // The frame-skip key sees a split move: same RAM, same switches.
        m.setCycleCounter(0);
        m.beginVideoEventFrame();
        v->onTimeJump();
        m.memWrite(0xC022, 0xF6);
        d.render(m);
        expect(at(130) == VidHDCard::colourTable(6), "a restarted record: one colour again, repainted");
    }

    {
        const auto mStorage = std::make_unique<Memory>();
        auto& m = *mStorage;
        m.setIIEMode(true);
        auto vc = std::make_unique<VidHDCard>(3);
        auto* v = vc.get();
        m.slotBus().plug(3, std::move(vc));
        m.setCycleCounter(1000);
        m.memWrite(0xC034, 9);
        m.setCycleCounter(0);
        m.memWrite(0xC022, 0xF6);
        expect(v->borderColourAt(0, 0) == VidHDCard::colourTable(9),
               "the first store after a cycle reset rebases both histories");

        v->setPanelTextColour(VidHDCard::kGreenP31);
        for (uint64_t cycle = 26; cycle <= 16384 + 26; ++cycle) {
            m.setCycleCounter(cycle);
            m.memWrite(0xC022, cycle % 2 == 0 ? 0xF1 : 0xF2);
        }
        uint32_t fg = 0, bg = 0;
        expect(v->textColoursAt(0, 0, fg, bg) &&
               fg == VidHDCard::colourTable(15) && bg == VidHDCard::colourTable(1),
               "the evicted store becomes the base and replaces the panel phosphor");
        m.setCycleCounter(16384 + 27);
        m.memWrite(0xC022, 0xF4);
        m.setCycleCounter(3 * 65 * 312 + 16384 + 28);
        m.memWrite(0xC022, 0xF3);
        expect(v->textColoursAt(0, 0, fg, bg) && bg == VidHDCard::colourTable(4),
               "after age eviction the last expired store supplies the base");
    }

    // The live register can have returned to $F0 after the beam drew tinted
    // lines. The composite paths must preserve the published tint anyway.
    for (bool mixed : {false, true}) {
        const auto mStorage = std::make_unique<Memory>();
        auto& m = *mStorage;
        m.setIIEMode(true);
        auto vc = std::make_unique<VidHDCard>(3);
        auto* v = vc.get();
        m.slotBus().plug(3, std::move(vc));
        auto prefs = v->preferences();
        prefs.videoMode = pom2::vidhd::VideoMode::NtscPal;
        v->setPreferences(prefs);
        for (uint16_t a = 0x0400; a < 0x0800; ++a) m.memWrite(a, 0xA0);
        m.memWrite(mixed ? 0xC050 : 0xC051, 0);
        if (mixed) {
            m.memWrite(0xC053, 0);
            m.memWrite(0xC057, 0);
        }
        m.setCycleCounter(0);
        m.beginVideoEventFrame();
        m.memWrite(0xC022, 0xF6);
        m.setCycleCounter(180 * 65);
        m.memWrite(0xC022, 0xF0);
        for (const auto mode : {Apple2Display::HiResMode::ColorAppleWin,
                                Apple2Display::HiResMode::ColorCompositeOECpu,
                                Apple2Display::HiResMode::ColorCompositeOE}) {
            if (!mixed && mode != Apple2Display::HiResMode::ColorAppleWin) continue;
            const auto dStorage = std::make_unique<Apple2Display>();
            auto& d = *dStorage;
            d.setCardVideoSource(v);
            d.setHiResMode(mode);
            d.setAppleWinSubMode(Apple2Display::AppleWinSubMode::Tv);
            d.render(m);
            const auto* p = d.pixels();
            const int w = d.width();
            expect(p[170 * w + w / 2] == VidHDCard::colourTable(6),
                   "composite preserves a beam tint even after the guest restores $F0");
            expect(p[185 * w + w / 2] == 0xFF000000u,
                   "lines after the $F0 store return to plain text");
        }
        if (mixed) {
            for (const auto videoMode : {pom2::vidhd::VideoMode::Hdtv,
                                         pom2::vidhd::VideoMode::NtscPal}) {
                prefs.videoMode = videoMode;
                v->setPreferences(prefs);
                v->setPanelBackground(0);  // plain $F0 throughout the frame
                const auto dStorage = std::make_unique<Apple2Display>();
                auto& d = *dStorage;
                d.setCardVideoSource(v);
                d.setHiResMode(Apple2Display::HiResMode::ColorCompositeOE);
                d.render(m);
                expect(d.signalProduced() &&
                       d.mixedCompositeUsesFramebuffer() == (videoMode == pom2::vidhd::VideoMode::Hdtv),
                       "an untinted MIXED band is crisp in HDTV and coloured in NTSC/PAL");
            }
        }
    }

    // ── 11. border geometry ([B] Brooks 2018, the prototype) ──────────────
    {
        VidHDCard c(3);
        auto g = c.borderGeometry(true);
        expect(g.side == 10.0f / 40.0f && g.top == 40.0f / 1000.0f,
               "Wide Borders: 10 bus cycles a side of 40, 40 lines of 1000");
        pom2::vidhd::Preferences prefs;
        prefs.wideBorders = false;
        c.setPreferences(prefs);
        g = c.borderGeometry(false);
        expect(g.side == 6.0f / 40.0f && g.top == 60.0f / 960.0f,
               "narrow: 6 cycles; the Apple's 192 lines centred in 1080");
        c.setPanelBorder(9);
        const auto mStorage = std::make_unique<Memory>();
        auto& m = *mStorage;
        VidexUltratermCard ultraterm(4);
        const auto dStorage = std::make_unique<Apple2Display>();
        auto& d = *dStorage;
        d.setCardVideoSource(&ultraterm);
        d.setCardVideoAlternate(&c);
        d.render(m);
        const auto rows = d.cardBorderRows();
        expect(rows.any && rows.geometry.side == g.side && rows.geometry.top == g.top,
               "the alternate VidHD supplies both the border colour and its geometry");
    }

    // ── 12. 640 mode: the palette quarters 8, 12, 0, 4 ───────────────────
    // [B] Apple IIgs Hardware Reference p. 96: the four dots of a byte take
    // their colours from palette entries 8-11, 12-15, 0-3 and 4-7. [D] MAME
    // apple2video.cpp @ e1479b7a reads 0, 4, 8, 12 — not followed.
    {
        std::vector<uint8_t> aux(0x10000, 0);
        // Each quarter its own colour family: 0-3 red, 4-7 green, 8-11 blue,
        // 12-15 grey — so a wrong quarter cannot pass by accident.
        for (int i = 0; i < 16; ++i) {
            const unsigned r = i < 4 ? 15 : (i >= 12 ? 8 : 0);
            const unsigned g = (i >= 4 && i < 8) ? 15 : (i >= 12 ? 8 : 0);
            const unsigned b = (i >= 8 && i < 12) ? 15 : (i >= 12 ? 8 : 0);
            aux[0x9E00 + i * 2]     = static_cast<uint8_t>((g << 4) | b);
            aux[0x9E00 + i * 2 + 1] = static_cast<uint8_t>(r);
        }
        aux[0x9D00] = 0x80;               // line 0: 640 mode, palette 0
        aux[0x2000] = 0x00;               // four dots, value 0 each
        VidHDCard c(3);
        c.setAuxRamOverride(aux.data());
        const auto p = paint(c);
        expect(px(p, 0, 0) == rgb(0, 0, 15), "640: dot 0 from the 8-11 quarter (blue)");
        expect(px(p, 1, 0) == rgb(8, 8, 8),  "640: dot 1 from the 12-15 quarter (grey)");
        expect(px(p, 2, 0) == rgb(15, 0, 0), "640: dot 2 from the 0-3 quarter (red)");
        expect(px(p, 3, 0) == rgb(0, 15, 0), "640: dot 3 from the 4-7 quarter (green)");

        // ── 13. scan-lines: the gap row at each level; HDTV B&W in grey ──
        pom2::vidhd::Preferences prefs;
        const pom2::vidhd::ScanLines levels[4] = {
            pom2::vidhd::ScanLines::Light, pom2::vidhd::ScanLines::Medium,
            pom2::vidhd::ScanLines::Dark, pom2::vidhd::ScanLines::No };
        // [C] firmware 1.15: gap = p − ((p >> s) & m) — Light 255 − 63,
        // Medium 255 − 127, Dark 0, No whole.
        const uint32_t expectGap[4] = { 0xFF000000u | (0xC0u << 16), 0xFF000000u | (0x80u << 16),
                                        0xFF000000u, rgb(0, 0, 15) };
        for (int i = 0; i < 4; ++i) {
            prefs.scanLines = levels[i];
            c.setPreferences(prefs);
            const auto q = paint(c);
            expect(px(q, 0, 4) == expectGap[i] && px(q, 0, 3) == rgb(0, 0, 15),
                   "the gap row's brightness: 75 / 50 / 0 / 100 %, the line itself whole");
        }
        prefs = {};
        prefs.videoMode = pom2::vidhd::VideoMode::HdtvBw;
        prefs.scanLines = pom2::vidhd::ScanLines::No;
        c.setPreferences(prefs);
        const auto q = paint(c);
        const uint32_t blueY = (114u * 255u + 500u) / 1000u;   // BT.601
        expect(px(q, 0, 0) == (0xFF000000u | (blueY << 16) | (blueY << 8) | blueY),
               "HDTV Black & White: the SHR picture in its luminance");
    }

    // ── 14. the Control Panel's colours ─────────────────────────────────
    {
        const auto mStorage = std::make_unique<Memory>();
        auto& m = *mStorage;
        m.setIIEMode(true);
        auto vc = std::make_unique<VidHDCard>(3);
        auto* v = vc.get();
        m.slotBus().plug(3, std::move(vc));
        uint32_t fg = 0, bg = 0;
        expect(!v->textColours(fg, bg), "power-on: white on black, no tint");
        v->setPanelTextColour(VidHDCard::kGreenP31);
        expect(v->textColours(fg, bg) && fg == VidHDCard::colourTable(16) &&
               bg == VidHDCard::colourTable(0) && v->screenColor() == 0xF0,
               "Green P31: a colour a nibble cannot hold, SCREENCOLOR untouched");
        v->setPanelBackground(2);
        v->setPanelBorder(9);
        expect(v->screenColor() == 0xF2 && v->borderColor() == 0x09 && v->panelTextColour() == 16,
               "background and border land in SCREENCOLOR / BORDERCOLOR, as the card's panel writes them");
        std::vector<uint8_t> blob;
        v->appendSnapshotState(blob);
        VidHDCard copy(3);
        copy.loadSnapshotState(blob.data(), blob.size());
        expect(copy.panelTextColour() == 16 && copy.screenColor() == 0xF2, "the phosphor is in the blob");
        m.memWrite(0xC022, 0x4F);
        expect(v->panelTextColour() == 4 && v->screenColor() == 0x4F,
               "a program's $C022 replaces the panel's phosphor");
        v->setPanelTextColour(9);
        expect(v->screenColor() == 0x9F, "a IIgs text colour from the panel is SCREENCOLOR's high nibble");
        m.memWrite(0xC06E, 0x09);
        v->onPowerCycle();
        expect(v->screenColor() == 0xF0 && v->borderColor() == 0 && !v->paused() &&
               v->panelTextColour() == 15, "power-off forgets everything (manual p. 3)");

        // Snapshot v3: every register; a v2 blob loads with the rest at
        // power-on; a v3 blob no card could write is refused whole.
        m.memWrite(0xC021, 0x80); m.memWrite(0xC02B, 0x20); m.memWrite(0xC068, 0x40);
        m.memWrite(0xC06E, 0x81);
        blob.clear();
        v->appendSnapshotState(blob);
        expect(blob.size() == 14 && blob[4] == 3, "VDHD v3 is 14 bytes");
        VidHDCard r(3);
        r.loadSnapshotState(blob.data(), blob.size());
        expect(r.monoColor() == 0x80 && r.langSel() == 0x20 && r.stateReg() == 0x40 && r.pauseMask() == 0x81,
               "v3: $C021 $C02B $C068 $C06E round-trip");
        std::vector<uint8_t> v2;
        v->appendVersion2Blob(v2);
        expect(VidHDCard::isVersion2Blob(v2.data(), v2.size()), "the v2 form is recognised");
        VidHDCard old(3);
        old.loadSnapshotState(v2.data(), v2.size());
        expect(old.monoColor() == 0 && old.pauseMask() == 1 && old.newVideo() == v->newVideo(),
               "v2: the four registers, the rest at power-on");
        auto bad = blob;
        bad[12] = 0x80;                            // bit 0 clear
        VidHDCard untouched(3);
        untouched.loadSnapshotState(bad.data(), bad.size());
        expect(untouched.monoColor() == 0, "a pause mask with bit 0 clear is refused");
        bad = blob;
        bad[13] = 5;
        untouched.loadSnapshotState(bad.data(), bad.size());
        expect(untouched.monoColor() == 0, "a panel colour that is not a phosphor is refused");
    }

    if (failures) { std::printf("vidhd_card: %d failure(s)\n", failures); return 1; }
    std::printf("vidhd_card: OK\n");
    return 0;
}
