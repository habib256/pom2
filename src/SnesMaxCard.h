// POM2 — GPL-3.0-or-later
#ifndef POM2_SNES_MAX_CARD_H
#define POM2_SNES_MAX_CARD_H
#include "SlotPeripheral.h"
#include <array>
#include <atomic>
#include <cstdint>
namespace pom2 {
// [B] Lukazi, "Game Controller - SNES MAX" (2021), How it works and
// Designing the solution: the two pads share latch and clock. Latch takes
// a button snapshot and subsequent clocks advance both serial outputs.
// [B] The card's own schematic (SNES_MAX.PNG, page image) and the designer's
// example code, in the download pack that post links. Two 74HCT139 halves and
// a 74HCT240, no register: a write pulses LATCH (A0 = 0) or CLOCK (A0 = 1)
// for its own /DEVSEL, a read puts the two data lines on D7 and D6. A1-A3 go
// nowhere, so each function answers at all sixteen offsets.
// The first button is there on the next cycle. The designer's Mario Bros
// routine (STA $C0C0 / LDY #8 / LDA $C0C0) reads it 6 cycles after the latch.
// [D] MAME bus/a2bus/snesmax.cpp:26-82 @ mame0289 holds LATCH for 7 ticks:
// POM2's rule until 2026-12-25, which gave that routine the button before.
// [D] bus/snes_ctrl/joypad.cpp:80-119 @ mame0289 supplies the serial button
// protocol (16 bits, then ones: `m_latch = temp | 0xffff0000`).
// Reference implementations: BSD-3-Clause, Vas Crabb and Fabio Priuli.
// Host state is live input; latched data and shifters are guest-visible state
// and therefore belong in rewind snapshots.
class SnesMaxCard final : public SlotPeripheral {
public:
    bool readsHostPadsItself() const override { return true; }   // a recording of host input cannot keep it
    explicit SnesMaxCard(int slot) : slot_(slot) {
        for (auto& pad : buttons_) pad.store(0, std::memory_order_relaxed);
    }
    std::string_view name() const override { return "SNES MAX"; }
    int getSlot() const { return slot_; }
    enum Button : uint16_t {
        B = 1, Y = 2, Select = 4, Start = 8,
        Up = 16, Down = 32, Left = 64, Right = 128,
        A = 256, X = 512, L = 1024, R = 2048
    };
    void setButtons(int player, uint16_t pressed);
    /// Bits 7-6 (pad 1 / pad 2) at every offset, the floating bus below them:
    /// [B] the schematic above, D7 and D6 only and no address line in the
    /// read path. [D] AppleWin SNESMAX.cpp:80-95 @ d3c98bae answers $C0n0
    /// alone; MAME answers everywhere, with ones in bits 5-0.
    /// Not modelled: an empty connector, pulled up (R1, R2), reads 1 for ever.
    uint8_t deviceSelectRead(uint8_t) override
    {
        return static_cast<uint8_t>((openBus() & 0x3F) | (data_ & 0xC0));
    }
    void deviceSelectWrite(uint8_t offset, uint8_t) override;
    void advanceCycles(int cycles) override;
    void onPowerCycle() override;
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t size) override;
private:
    void clock();
    void latch();
    int slot_;
    std::array<std::atomic<uint16_t>, 2> buttons_{};
    std::array<uint32_t, 2> shift_{};
    uint8_t data_ = 0xFF;
    // Always 0 now. A record of 1.3.3 or before can hold what was left of the
    // seven-tick pulse: kept as read, and the latch ends at the next cycle.
    double latchRemaining_ = 0.0;
};
}
#endif
