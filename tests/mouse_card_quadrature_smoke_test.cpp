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

// A synthetic 68705 ROM polls Port B. Inspect the live pins in MSE1.

#include "MouseCard.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <vector>
#include "TestTempPath.h"

namespace {

std::vector<uint8_t> haltRom()
{
    std::vector<uint8_t> rom(0x800, 0xFF);
    rom[0x80] = 0x20; rom[0x81] = 0xFE;     // BRA -2 at $0080
    // BRA $0080 reset
    rom[0x7FE] = 0x00; rom[0x7FF] = 0x80;
    return rom;
}

std::string writeBlob(const std::vector<uint8_t>& bytes, const std::string& s)
{
    const std::string p = pom2test::tempPath("pom2_mouse_q_" + s);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    return p;
}

void test_set_host_mouse_does_not_crash()
{
    auto slotRom = haltRom();    // any 2 KB blob works for the slot side
    const auto p1 = writeBlob(slotRom, "any_slot.bin");
    const auto p2 = writeBlob(haltRom(), "any_mcu.bin");

    MouseCard card(4);
    assert(card.loadRoms(p1, p2));
    card.onReset();

    // Walk through a few host positions — should not throw / crash.
    for (int x = 0; x < 256; x += 17) {
        card.setHostMouse(static_cast<uint8_t>(x), 0, false);
        card.advanceCycles(100);
    }
    // Button transitions.
    card.setHostMouse(0, 0, true);
    card.advanceCycles(50);
    card.setHostMouse(0, 0, false);
    card.advanceCycles(50);

    std::remove(p1.c_str());
    std::remove(p2.c_str());
}

void test_direction_on_both_edges()
{
    auto rom = haltRom();
    rom[0x80] = 0xB6; rom[0x81] = 0x01; // LDA $01
    rom[0x82] = 0x20; rom[0x83] = 0xFC; // BRA $0080
    const auto path = writeBlob(rom, "poll.bin");
    MouseCard card(4);
    assert(card.loadRoms(path, path));
    card.onReset();
    auto sample = [&](uint8_t x, uint8_t y, bool down) {
        card.setHostMouse(x, y, down);
        card.advanceCycles(100);
        std::vector<uint8_t> state;
        card.appendSnapshotState(state);
        return state.at(8) & 0x8F; // PB7 button, PB3..0 Y and X
    };
    assert(sample(0, 0, false) == 0x8F);
    assert(sample(255, 1, false) == 0x84); // X− Y+, falling gates
    assert(sample(0, 0, true) == 0x0B);    // X+ Y−, rising gates
    assert(sample(1, 255, true) == 0x01);  // X+ Y−, falling gates
    assert(sample(0, 0, false) == 0x8E);   // X− Y+, rising gates
    assert(sample(0, 0, false) == 0x8E);
    std::remove(path.c_str());
}

}  // namespace

int main()
{
    test_set_host_mouse_does_not_crash();
    test_direction_on_both_edges();

    std::printf("OK mouse_card_quadrature_smoke\n");
    return 0;
}
