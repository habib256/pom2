// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
#pragma once

#include "M6502.h"
#include "Memory.h"

#include <cassert>
#include <cstdint>
#include <initializer_list>

namespace pom2test {

// [B] Apple Mouse TN #4 (Nov 1988, Developer CD vol. 2 p. 410) reports
// an unclaimed IRQ if SERVEMOUSE runs more than a frame late. Compare the
// same isolated motion at several delays on both slot-4 implementations.
// [C] 341-0269 + 341-0270-C in POM2. Each call parks in a loop with SEI.
template<typename Card, typename Call>
void checkLateMouseService(Card& card, Memory& mem, M6502& cpu, Call call)
{
    constexpr int frame = 65 * 262;
    uint8_t x = 4;
    for (int delay : {0, frame, 3 * frame, 60'000}) {
        // [B] AppleMouse II manual p. 47. READMOUSE clears the interrupt
        // bits at $0778 + slot. No READ between motion and service.
        call(0x14);
        assert(!(mem.memRead(0x077C) & 0x0E));
        assert(!card.slotIrqAsserted());
        card.setHostMouse(x++, 0, false);
        for (int left = 2 * frame; left > 0 && !card.slotIrqAsserted();)
            left -= cpu.run(1);
        assert(card.slotIrqAsserted());
        // Measure from IRQ assertion, independent of the motion's phase.
        for (int left = delay; left > 0;) left -= cpu.run(1);
        assert(card.slotIrqAsserted());
        call(0x13);
        assert(!(cpu.getStatusRegister() & 1));
        assert((mem.memRead(0x077C) & 0x0E) == 2);
        assert(!card.slotIrqAsserted());
        call(0x13);
        assert((cpu.getStatusRegister() & 1) && "the same IRQ was claimed twice");
    }
}

} // namespace pom2test
