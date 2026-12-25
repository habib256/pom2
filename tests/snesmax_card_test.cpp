// POM2 — GPL-3.0-or-later
#include "SnesMaxCard.h"
#include "M6502.h"
#include "Memory.h"
#include "SlotBus.h"
#include "SlotCardFactory.h"
#include "SlotConfigurationCoordinator.h"
#include <cassert>
#include <memory>
#include <vector>

using pom2::SnesMaxCard;
static std::vector<uint8_t> capture(const SnesMaxCard& card)
{
    std::vector<uint8_t> blob;
    card.appendSnapshotState(blob);
    return blob;
}
int main()
{
    for (int slot = 1; slot <= 7; ++slot) {
        auto made = pom2::SlotCardFactory{}.create({"snesmax", slot});
        assert(made);
        auto* card = dynamic_cast<SnesMaxCard*>(made.card.get());
        assert(card && card->getSlot() == slot);
        SlotBus bus;
        bus.plug(slot, std::move(made.card));
        assert(pom2::SlotConfigurationCoordinator{}.captureLive(bus).keys[slot] == "snesmax");
    }
    SnesMaxCard card(4);
    assert(card.deviceSelectRead(0) == 0xFF);
    const uint16_t p0 = SnesMaxCard::B | SnesMaxCard::Start | SnesMaxCard::A | SnesMaxCard::R;
    const uint16_t p1 = SnesMaxCard::Y | SnesMaxCard::Select | SnesMaxCard::Left | SnesMaxCard::X;
    card.setButtons(0, p0); card.setButtons(1, p1);
    card.deviceSelectWrite(0, 0);
    // [B] The card's schematic: LATCH is the write's own /DEVSEL, so the first
    // button is on the bus at the next cycle (here: none was needed).
    assert(card.deviceSelectRead(0) == 0x7F);
    // A 1.3.3 record taken inside the old seven-tick pulse: 1.0 tick left.
    auto pendingLatch = capture(card);
    pendingLatch[4] = 0xFF;
    pendingLatch[11] = 0xF0; pendingLatch[12] = 0x3F;   // IEEE binary64 1.0
    card.loadSnapshotState(pendingLatch.data(), pendingLatch.size());
    assert(capture(card) == pendingLatch);
    SnesMaxCard twin(4);
    twin.setButtons(0, p0); twin.setButtons(1, p1);
    twin.loadSnapshotState(pendingLatch.data(), pendingLatch.size());
    card.advanceCycles(1); twin.advanceCycles(1);
    assert(capture(card) == capture(twin));
    for (int bit = 0; bit < 16; ++bit) {
        const uint8_t expected = static_cast<uint8_t>(0x3F |
            ((p0 & (1u << bit)) ? 0 : 0x80) | ((p1 & (1u << bit)) ? 0 : 0x40));
        // [B] The schematic: bits 7-6 at all sixteen offsets, the rest is the
        // floating bus — $FF on a standalone card. Reads never clock.
        for (int mirror = 0; mirror < 16; ++mirror)
            assert(card.deviceSelectRead(mirror) == expected);
        // A changed live pad cannot change the latched serial word.
        card.setButtons(0, 0); card.setButtons(1, 0);
        const auto saved = capture(card);
        SnesMaxCard restored(4);
        restored.loadSnapshotState(saved.data(), saved.size());
        card.deviceSelectWrite(15, 0xFF); restored.deviceSelectWrite(1, 0);
        assert(capture(card) == capture(restored));
    }
    assert(card.deviceSelectRead(0) == 0x3F); // trailing serial bits are high before inversion
    card.setButtons(0, SnesMaxCard::Up | SnesMaxCard::Down | SnesMaxCard::Left | SnesMaxCard::Right);
    card.deviceSelectWrite(14, 0);
    for (int bit = 0; bit < 8; ++bit) {
        const bool pressed = bit == 4 || bit == 6;
        assert(bool(card.deviceSelectRead(0) & 0x80) != pressed);
        card.deviceSelectWrite(1, 0);
    }
    const auto saved = capture(card);
    for (size_t length = 0; length < saved.size(); ++length) {
        card.loadSnapshotState(saved.data(), length);
        assert(capture(card) == saved);
    }
    auto corrupt = saved;
    for (size_t n = 5; n < 13; ++n) corrupt[n] = 0;
    corrupt[11] = 0x20; corrupt[12] = 0x40; // IEEE binary64 8.0, outside the pulse
    card.loadSnapshotState(corrupt.data(), corrupt.size());
    assert(capture(card) == saved);
    corrupt = saved; corrupt[0] = '?';
    card.loadSnapshotState(corrupt.data(), corrupt.size());
    assert(capture(card) == saved);
    card.onReset();
    assert(capture(card) == saved); // RESET is not wired to the SNES connector
    card.onPowerCycle();
    assert(card.deviceSelectRead(0) == 0xFF);

    // The designer's own routine, from his Mario Bros conversion notes: the
    // first button is read 6 cycles after the latch. Run twice, so a stale
    // bit from the first pass (A, the ninth button) would show.
    {
        auto memory = std::make_unique<Memory>();
        Memory& mem = *memory;
        M6502 cpu(&mem);
        auto pad = std::make_unique<SnesMaxCard>(4);
        auto* pads = pad.get();
        mem.slotBus().plug(4, std::move(pad));
        const uint8_t code[] = {
            0x8D, 0xC0, 0xC0,          // STA $C0C0   latch
            0xA0, 0x08,                // LDY #$08
            0xAD, 0xC0, 0xC0,          // LDA $C0C0
            0x2A, 0x2E, 0xEB, 0x12,    // ROL / ROL $12EB   controller 1
            0x2A, 0x2E, 0xFB, 0x12,    // ROL / ROL $12FB   controller 2
            0x8D, 0xC1, 0xC0,          // STA $C0C1   clock
            0x88, 0xD0, 0xEF };        // DEY / BNE LDA
        for (size_t n = 0; n < sizeof code; ++n) mem.writeRamUnchecked(uint16_t(0x34A + n), code[n]);
        pads->setButtons(0, SnesMaxCard::B | SnesMaxCard::Right);
        pads->setButtons(1, SnesMaxCard::Left);
        for (int pass = 0; pass < 2; ++pass) {
            cpu.setProgramCounter(0x34A);
            for (int steps = 0; cpu.getProgramCounter() != 0x360; ++steps) {
                assert(steps < 200);
                cpu.step();
            }
            assert(mem.memRead(0x12EB) == 0x7E && mem.memRead(0x12FB) == 0xFD);
        }
    }

    // The exact slot bus dispatch, including mirrors and paced latch.
    SlotBus bus;
    auto device = std::make_unique<SnesMaxCard>(4);
    device->setButtons(0, SnesMaxCard::B);
    bus.plug(4, std::move(device));
    bus.deviceSelectWrite(0xC0C0, 0);
    assert(bus.deviceSelectRead(0xC0C0) == 0x7F);
    assert(bus.deviceSelectRead(0xC0CF) == 0x7F);   // A1-A3 are not decoded
}
