// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstring>

namespace pom2 {
// All access under the card mutex. No allocation or UI callbacks in the mixer.
struct AyInspector {
    struct Event { uint64_t cycle; uint8_t reg, value; };
    static constexpr unsigned capacity = 256;
    Event events[capacity]{};
    unsigned head = 0, count = 0;
    uint64_t last[16]{}, renderedUntil = 0;
    bool seen[16]{}, valid = false;
    uint8_t cpu[16]{}, audio[16]{};
    uint32_t noise = 0;
    int step = 0, level = 0;
    void push(uint64_t cycle, uint8_t reg, uint8_t value) {
        if (reg == 255) std::memset(seen, 0, sizeof seen);
        else if (reg < 16) { last[reg] = cycle; seen[reg] = true; }
        else return;
        events[head] = {cycle, reg, value};
        head = (head + 1) % capacity;
        if (count < capacity) ++count;
    }
    template<class Synth>
    void publish(uint64_t cursor, const uint8_t* regs, const Synth& synth) {
        renderedUntil = cursor;
        std::memcpy(audio, regs, 16);
        noise = synth.noiseLfsr;
        step = synth.envStep;
        level = (step & 15) ^ synth.envAttack;
        valid = true;
    }
};
}
