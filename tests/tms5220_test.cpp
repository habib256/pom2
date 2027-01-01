// POM2 — GPL-3.0-or-later
#include "Tms5220.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <vector>
namespace {
std::vector<uint8_t> phrase() {
    std::vector<uint8_t> bits;
    auto field = [&](unsigned value, int width) {
        for (int i = width - 1; i >= 0; --i) bits.push_back((value >> i) & 1);
    };
    field(10,4); field(0,1); field(20,6);
    for (int width : {5,5,4,4,4,4,4,3,3,3}) field(1u << (width - 1), width);
    for (int i = 0; i < 8; ++i) { field(10,4); field(1,1); field(20,6); }
    field(15,4);
    std::vector<uint8_t> bytes((bits.size() + 7) / 8 + 2, 0);
    for (size_t i = 0; i < bits.size(); ++i) bytes[i / 8] |= bits[i] << (i % 8);
    return bytes;
}
// TI TMS5220C, §§2.2–2.3 and Fig. 4-1. Fields go MSB first, bytes
// enter the FIFO bit 0 first. Unused payload defaults to silence.
using Chip = pom2::Tms5220;
using Bytes = std::vector<uint8_t>;
struct Stream {
    std::array<uint8_t, 16> data{};
    unsigned bits = 0;
    void put(unsigned value, unsigned width) {
        while (width) {
            assert(bits < 128);
            data[bits / 8] |= ((value >> --width) & 1u) << (bits % 8);
            ++bits;
        }
    }
    void start(Chip& chip, int count = 16) const {
        chip.write(0x60);
        for (int i = 0; i < count; ++i) chip.write(data[i]);
    }
};

Bytes state(const Chip& chip) {
    Bytes out;
    chip.appendSnapshot(out);
    return out;
}

void advance(Chip& chip, unsigned n = 1) {
    std::array<int16_t, 256> samples;
    assert(n <= samples.size());
    chip.process(samples.data(), n);
}

// The first 20 snapshot bytes are the FIFO, head, tail, count and bit cursor.
int available(const Chip& chip) {
    const auto b = state(chip);
    return 8 * b[18] - b[19];
}

void nextFrame(Chip& chip) {
    const int before = available(chip);
    for (int n = 0; n < 800; ++n) {
        advance(chip);
        if (available(chip) != before) return;
    }
    assert(false && "no frame consumed");
}

void checkStopPurge() {
    for (int count = 9; count <= 16; ++count) {
        Chip chip;
        Stream stop;
        stop.put(15, 4);
        stop.start(chip, count);
        for (int i = 0; i < 800 && (chip.status() & 0x80); ++i) advance(chip);
        assert(chip.status() == 0x60 && chip.ready());
        const auto end = state(chip);
        assert(std::all_of(end.begin(), end.begin() + 20, [](uint8_t b) { return b == 0; }));
    }
}

void checkStopRefill() {
    Chip chip;
    Stream stop;
    stop.put(0, 4);
    stop.put(15, 4);
    stop.start(chip, 9);
    nextFrame(chip);
    nextFrame(chip);
    assert(chip.status() == 0xC0);
    chip.write(0x00); // back to nine during the final interpolation
    const auto pending = state(chip);
    Chip restored;
    assert(restored.loadSnapshot(pending.data(), pending.size()));
    for (auto* c : {&chip, &restored}) {
        advance(*c, 200);
        assert(!(c->status() & 0x80));
        assert(available(*c) == 0);
    }
    assert(state(chip) == state(restored));
}

void checkEmptyExit() {
    for (unsigned rate = 0; rate < 4; ++rate) {
        Chip chip;
        chip.write(rate);
        Stream{}.start(chip, 9);
        for (int i = 0; i < 17; ++i) nextFrame(chip);
        assert(available(chip) == 4 && chip.status() == 0xC0);
        nextFrame(chip);
        assert(available(chip) == 0 && chip.status() == 0x60);
    }
}

// Figure 2-5. STOP consumes exactly the last four bits. Check the
// emulator's BE-first choice separately from a stop with data left.
void checkStopAtEmpty() {
    for (int rate = 0; rate < 4; ++rate) {
        Chip chip;
        chip.write(rate);
        Stream stream;
        for (int i = 0; i < 17; ++i) stream.put(0, 4);
        stream.put(15, 4);
        stream.start(chip, 9);
        for (int i = 0; i < 17; ++i) nextFrame(chip);
        assert(available(chip) == 4 && chip.status() == 0xC0);
        const auto saved = state(chip);
        Chip copy;
        assert(copy.loadSnapshot(saved.data(), saved.size()));
        for (Chip* c : {&chip, &copy}) {
            nextFrame(*c);
            assert(available(*c) == 0 && c->status() == 0x60);
            c->write(0x60);
            assert(available(*c) == 0);
        }
        assert(state(chip) == state(copy));
    }
}

void checkTruncatedFrame() {
    Chip chip;
    Stream stream;
    for (int i = 0; i < 2; ++i) {
        stream.put(8, 4);
        stream.put(0, 1);
        stream.put(4, 6);
        stream.put(0, 20);
        stream.put(0, 19);
    }
    stream.start(chip, 9); // 50 bits then 22 of 50, truncated inside K3
    nextFrame(chip);
    assert(available(chip) == 22 && chip.status() == 0xC0);
    nextFrame(chip);
    assert(available(chip) == 0 && chip.status() == 0x60);
    chip.write(0x10);
    assert(chip.status() == 0xFF); // Read Byte, no speech ROM
}

void checkCommandAfterEmpty() {
    Chip chip;
    Stream{}.start(chip, 9);
    for (int i = 0; i < 18; ++i) nextFrame(chip);
    chip.write(0x60);
    assert(available(chip) == 0); // command, not a tenth data byte
    for (int i = 0; i < 8; ++i) chip.write(0);
    assert(chip.status() == 0x40);
    chip.write(0);
    assert(chip.status() == 0x80);
}

void checkRateAliases() {
    // Table 2-2: D7, D5, D3 are don't-care. Same state for each alias.
    for (int mode = 0; mode < 8; ++mode) {
        Chip base;
        base.write(mode & 4 ? 4 : mode); // Fig. 2-7 ignores the fixed code in variable mode
        for (int mask : {0, 8, 32, 40, 128, 136, 160, 168}) {
            Chip alias;
            alias.write(mode | mask);
            assert(state(alias) == state(base));
        }
    }
}

void checkLegacyRateSnapshot() {
    Chip chip;
    chip.write(4);
    Stream{}.start(chip);
    auto old = state(chip);
    Chip legacy;
    assert(old.at(79) == 4); // appendSnapshot: rate after pitch_zero
    old[79] = 15; // previous builds retained D3 and the fixed code
    assert(legacy.loadSnapshot(old.data(), old.size()) && state(legacy) == old);
    for (int i = 0; i < 1000; ++i) {
        advance(chip);
        advance(legacy);
        assert(available(chip) == available(legacy));
        assert(chip.status() == legacy.status());
    }
}

void checkFixedPeriods() {
    for (unsigned code = 0; code < 4; ++code) {
        Chip chip;
        chip.write(code);
        Stream{}.start(chip);
        nextFrame(chip);
        assert(available(chip) == 124);
        advance(chip, 199 - 50 * code);
        assert(available(chip) == 124);
        advance(chip);
        assert(available(chip) == 120);
    }
}

void checkVariablePeriods() {
    Chip chip;
    chip.write(4);
    Stream stream;
    for (int code : {3, 0, 2, 1}) {
        stream.put(code, 2);
        stream.put(0, 4);
    }
    stream.start(chip);
    nextFrame(chip);
    int left = 122;
    for (int period : {50, 200, 100, 150}) {
        advance(chip, period - 1);
        assert(available(chip) == left);
        advance(chip);
        left -= 6;
        assert(available(chip) == left);
    }
}

void checkFrameWidths() {
    for (unsigned extra : {0, 2}) {
        Chip chip;
        chip.write(extra ? 4 : 0);
        Stream stream;
        // Energy, repeat, pitch, then K1..K4 and (voiced only) K5..K10.
        for (int kind = 0; kind < 3; ++kind) {
            stream.put(0, extra);
            stream.put(5, 4);
            stream.put(kind == 1, 1);
            stream.put(kind == 2 ? 0 : 1, 6);
            if (kind != 1) for (int n : {5, 5, 4, 4}) stream.put(0, n);
            if (kind == 0) for (int n : {4, 4, 4, 3, 3, 3}) stream.put(0, n);
        }
        stream.put(0, extra); stream.put(0, 4);   // silence
        stream.put(0, extra); stream.put(15, 4);  // stop
        stream.start(chip);
        int left = 128;
        for (int width : {50, 11, 29, 4, 4}) {
            nextFrame(chip);
            left -= width + extra;
            assert(available(chip) == left);
        }
        assert(state(chip)[33] == 15);
    }
}

void checkInterruptLatch() {
    // Snapshot byte 27 is the chip's /INT latch. The slot has no wire to it.
    Chip chip;
    chip.write(0x60);
    assert(state(chip)[27]);
    assert(chip.status() == 0x60 && !state(chip)[27]);
    for (int i = 0; i < 9; ++i) chip.write(0);
    nextFrame(chip);
    assert(!state(chip)[27]);
    nextFrame(chip);
    assert(state(chip)[27] && chip.status() == 0xC0);
    assert(!state(chip)[27]);
    for (int i = 0; i < 16; ++i) nextFrame(chip);
    assert(state(chip)[27]);
    chip.write(0x70);
    assert(!state(chip)[27]);
}

void checkResetRouting() {
    Chip chip;
    chip.write(0x60);
    chip.write(0x70);
    assert(chip.status() == 0x40 && available(chip) == 8);
    chip.reset();
    assert(chip.status() == 0x60 && available(chip) == 0);
    chip.write(0x50);
    assert(chip.status() & 0x80);
    chip.write(0x70);
    assert(chip.status() == 0x60 && chip.ready());
}
}
int main() {
    checkStopPurge();
    checkStopRefill();
    checkEmptyExit();
    checkStopAtEmpty();
    checkTruncatedFrame();
    checkCommandAfterEmpty();
    checkRateAliases();
    checkLegacyRateSnapshot();
    checkFixedPeriods();
    checkVariablePeriods();
    checkFrameWidths();
    checkInterruptLatch();
    checkResetRouting();
    pom2::Tms5220 chip;
    assert(chip.status() == 0x60 && chip.ready());
    chip.write(0x60);
    const auto bytes = phrase();
    for (int i = 0; i < 8; ++i) chip.write(bytes[i]);
    assert(chip.status() == 0x40);
    chip.write(bytes[8]); assert((chip.status() & 0x80) != 0);
    size_t fed = 9;
    std::vector<int16_t> samples;
    for (int i = 0; i < 4000; ++i) {
        while (fed < bytes.size() && chip.ready()) chip.write(bytes[fed++]);
        int16_t sample; chip.process(&sample, 1); samples.push_back(sample);
    }
    assert(fed == bytes.size() && !(chip.status() & 0x80));
    assert(std::count_if(samples.begin(), samples.end(), [](int16_t v) { return std::abs(int(v)) > 500; }) > 100);
    assert(std::all_of(samples.end() - 200, samples.end(), [](int16_t v) { return v == -1; }));
    // FIFO full writes are ignored; a $70 in external mode is speech data.
    chip.reset(); chip.write(0x60);
    for (int i = 0; i < 16; ++i) chip.write(0);
    assert(!chip.ready());
    std::vector<uint8_t> full; chip.appendSnapshot(full);
    chip.write(0x70);
    std::vector<uint8_t> after; chip.appendSnapshot(after); assert(after == full);
    // Emptying a FIFO stops speech; BL/BE recover without a host audio device.
    std::array<int16_t, 8000> silence{}; chip.process(silence.data(), unsigned(silence.size()));
    assert(chip.status() == 0x60 && chip.ready());
    chip.write(0x70); assert(chip.status() == 0x60);
    // Exact continuation at an arbitrary point inside an interpolated frame.
    chip.write(0x60);
    for (size_t i = 0; i < 16; ++i) chip.write(bytes[i]);
    chip.process(silence.data(), 471);
    std::vector<uint8_t> saved; chip.appendSnapshot(saved);
    pom2::Tms5220 restored;
    assert(restored.loadSnapshot(saved.data(), saved.size()));
    std::array<int16_t, 600> one{}, split{};
    chip.process(one.data(), unsigned(one.size()));
    for (size_t i = 0; i < split.size(); ++i) restored.process(&split[i], 1);
    assert(one == split && chip.status() == restored.status());
    // Invalid state is refused without mutation.
    saved[16] = 255;
    std::vector<uint8_t> before; restored.appendSnapshot(before);
    assert(!restored.loadSnapshot(saved.data(), saved.size()));
    after.clear(); restored.appendSnapshot(after); assert(before == after);
    // A late refill: SPEN rises on the byte that lifts Buffer Low, and MAME
    // (tms5220.cpp:688-712) zeroes the frame it will interpolate from, as
    // SPEAK EXTERNAL does: stale indices from a phrase that ran dry must not
    // survive into the resumed one. Offsets are appendSnapshot's.
    {
        pom2::Tms5220 late; late.write(0x60);
        for (int i = 0; i < 8; ++i) late.write(bytes[i]);   // BL still set
        std::vector<uint8_t> st; late.appendSnapshot(st);
        st[29] = st[30] = 0;                  // OLDE, OLDP
        st[33] = 5; st[34] = 3; st[35] = 9;   // energy, pitch, k0 indices
        st[76] = st[77] = 0;                  // uv_zpar, zpar
        assert(late.loadSnapshot(st.data(), st.size()));
        late.write(bytes[8]);                 // ninth byte: SPEN edge
        std::vector<uint8_t> got; late.appendSnapshot(got);
        assert(got[21] == 1);                                  // SPEN
        assert(got[29] == 1 && got[30] == 1);
        assert(got[33] == 0 && got[34] == 0 && got[35] == 0 && got[39] == 15 && got[42] == 7);
        assert(got[76] == 1 && got[77] == 1);
    }
    // Read Byte ($10) while talking is held until talk status falls, not run
    // at once: the status stays readable mid-utterance (MAME :1395-1415).
    {
        pom2::Tms5220 rb; rb.write(0x60);
        for (int i = 0; i < 9; ++i) rb.write(bytes[i]);
        assert(rb.status() & 0x80);           // talking
        rb.write(0x10);                       // speak-external: this is DATA
        pom2::Tms5220 cmd;                    // command mode instead:
        cmd.write(0x50);                      // SPEAK from the (absent) VSM
        assert(cmd.status() & 0x80);
        cmd.write(0x10);
        assert(cmd.status() != 0xFF && (cmd.status() & 0x80) && "Read Byte ran mid-speech");
    }
    // A later command clears a held Read Byte: MAME tms5220.cpp @ mame0289
    // loads every command into the register (:1395) and SPEAK EXTERNAL
    // leaves it NOCOMMAND (:1505). A held $10 that survived the $60 would
    // fire when that utterance ends: the first status read would give $FF.
    // No status read between the $60 and the end: a read would consume it.
    {
        pom2::Tms5220 chip2; chip2.write(0x50);       // SPEAK (no VSM)
        assert(chip2.status() & 0x80);
        chip2.write(0x10);                            // held while TS=1
        assert(chip2.status() != 0xFF && (chip2.status() & 0x80));
        chip2.write(0x60);                            // SPEAK EXTERNAL
        assert(state(chip2)[22]);                     // still accepting FIFO data
        size_t fed2 = 0;
        for (int i = 0; i < 4000; ++i) {
            while (fed2 < bytes.size() && chip2.ready()) chip2.write(bytes[fed2++]);
            int16_t sample; chip2.process(&sample, 1);
        }
        assert(fed2 == bytes.size());
        const uint8_t first = chip2.status();
        assert(first != 0xFF && !(first & 0x80) && "stale Read Byte fired at end of speech");
    }
    std::cout << "TMS5220C: FIFO, voiced synthesis, stop/underflow and exact continuation OK\n";
    return 0;
}
