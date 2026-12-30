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

// ClockCard smoke test — pins the ProDOS clock-detection signature and
// the uPD1990AC bit-bang protocol the card emulates so ProDOS's hard-
// coded ThunderClock+ driver can talk to it. The driver lives inside
// ProDOS itself; here we drive the chip from C++ exactly as a host
// would and assert it serialises out the right BCD bytes.

#include "ClockCard.h"
#include "M6502.h"
#include "Memory.h"
#include "ResourcePaths.h"

#include <algorithm>
#include <cassert>
#include <filesystem>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <memory>
#include <string>
#include <vector>

namespace {

constexpr uint8_t kBitDataIn = 0x01;
constexpr uint8_t kBitClk    = 0x02;
constexpr uint8_t kBitStb    = 0x04;
// Mode bits live in bits 3..5. MODE_TIME_READ = 0b011 → 0x18 raw.
constexpr uint8_t kModeTimeReadShifted = 0x03 << 3;     // 0x18
// MODE_SHIFT = 0b001 → 0x08: the only mode in which CLK moves the register
// (MAME `upd1990a.cpp:393`).
constexpr uint8_t kModeShiftShifted    = 0x01 << 3;     // 0x08

std::tm fixedTime_2026_05_09_14_37_42()
{
    std::tm t{};
    t.tm_year  = 126;     // 2026 - 1900
    t.tm_mon   = 4;       // May (0-indexed)
    t.tm_mday  = 9;
    t.tm_hour  = 14;
    t.tm_min   = 37;
    t.tm_sec   = 42;
    t.tm_wday  = 6;       // Saturday
    return t;
}

void testSignature()
{
    ClockCard card(4);
    // ProDOS scans for these exact bytes at the listed offsets. This is the
    // real contract and holds whichever ROM the card ended up with — the
    // ctor loads `roms/thunderclock_u9_v1.3.bin` when the user has it, and
    // `tryLoadDump` rejects any dump that lacks this signature.
    assert(card.slotRomRead(0x00) == 0x08);     // PHP
    assert(card.slotRomRead(0x02) == 0x28);     // PLP
    assert(card.slotRomRead(0x04) == 0x58);     // CLI
    assert(card.slotRomRead(0x06) == 0x70);     // BVS

    if (card.romFromDump()) {
        // Everything below describes POM2's SYNTHETIC ROM layout, which a
        // real Thunderware EPROM has no reason to share: it puts its own
        // firmware in those bytes. Asserting them unconditionally made this
        // test fail the moment a user dropped the genuine dump into roms/ —
        // a green suite that turns red because the emulator got *more*
        // faithful is a broken test, not a broken card.
        std::printf("clock_card_smoke: real dump present (%s) — synthetic "
                    "filler bytes not asserted\n", card.romSource().c_str());
        return;
    }
    // BVS operand must be 0 so the no-overflow path also lands at $Cs08.
    assert(card.slotRomRead(0x07) == 0x00);
    // Filler bytes between signature ops are 1-byte instructions so the
    // CPU can walk straight through if anything ever JMPs to $Cs00.
    assert(card.slotRomRead(0x01) == 0xD8);     // CLD
    assert(card.slotRomRead(0x03) == 0xD8);     // CLD
    assert(card.slotRomRead(0x05) == 0x78);     // SEI (re-disable IRQ)
    // $Cs08 SEC (read) and $Cs0B CLC (write) — the Thunderware entry
    // convention ProDOS's driver calls (testProDosClockCall runs it).
    assert(card.slotRomRead(0x08) == 0x38);
    assert(card.slotRomRead(0x0B) == 0x18);
}

// What ProDOS's clock driver does with the card (Apple II Technical Note
// ProDOS #1; bytes read out of the ProDOS kernel on CHROMABREAK.po):
// `LDA #$A3 / JSR $Cn0B / JSR $Cn08`, then it parses $200. Runs on a real
// 6502 against the card's ROM page and returns the 17 bytes it left there.
std::string runProDosClockCall(std::unique_ptr<ClockCard> card)
{
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    // The Thunderware EPROM borrows Monitor routines; the fallback does not.
    const std::string rom = pom2::findResource("roms/apple2p.rom");
    if (!rom.empty()) mem.loadAppleIIRom(rom.c_str());
    mem.slotBus().plug(4, std::move(card));
    const uint8_t prog[] = { 0xA9, 0xA3, 0x20, 0x0B, 0xC4,   // LDA #'#' JSR $C40B
                             0x20, 0x08, 0xC4,               // JSR $C408
                             0x4C, 0x08, 0x03 };             // JMP *
    for (uint16_t i = 0; i < sizeof(prog); ++i) mem.memWrite(uint16_t(0x300 + i), prog[i]);
    for (uint16_t a = 0x200; a < 0x220; ++a) mem.memWrite(a, 0x00);
    cpu.hardReset();
    cpu.setProgramCounter(0x300);
    for (int guard = 0; guard < 400000 && cpu.getProgramCounter() != 0x308; ++guard)
        cpu.run(1);
    assert(cpu.getProgramCounter() == 0x308 && "the clock call never returned");
    std::string out;
    for (uint16_t a = 0x200; a < 0x211; ++a) out.push_back(char(mem.memRead(a) & 0x7F));
    return out;
}

// [B] ThunderClock Plus chapters IV–V. Exercise the firmware entries
// via the emulated 6502 with nontrivial incoming X/Y and both ASCII forms.
void testFirmwareInterface(bool dump, int slot)
{
    auto owned = ClockCard::makeForTest(slot, &fixedTime_2026_05_09_14_37_42, dump);
    auto* card = owned.get();
    if (dump && (!card->romFromDump() || !card->takesC800())) return;
    assert(!card->romLayoutError());
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    const auto rom = pom2::findResource("roms/apple2p.rom");
    if (dump && rom.empty()) return;
    if (!rom.empty()) mem.loadAppleIIRom(rom.c_str());
    mem.slotBus().plug(slot, std::move(owned));
    cpu.hardReset();
    auto call = [&](uint8_t offset, uint8_t value) {
        const uint8_t program[] = {0xA9, value, 0x20, offset, uint8_t(0xC0 + slot)};
        for (unsigned i = 0; i < sizeof(program); ++i) mem.memWrite(uint16_t(0x300 + i), program[i]);
        cpu.setProgramCounter(0x300);
        cpu.setXRegister(0x57);
        cpu.setYRegister(0x26);
        for (int n = 0; n < 400000 && cpu.getProgramCounter() != 0x305; ++n) cpu.run(1);
        assert(cpu.getProgramCounter() == 0x305);
        assert(cpu.getYRegister() == 0x26);
        if (offset == 11) assert(cpu.getXRegister() == 0x57 && cpu.getAccumulator() == value);
    };
    auto read = [&](const std::string& expected) {
        call(8, 0);
        assert(cpu.getXRegister() == expected.size());
        for (size_t i = 0; i < expected.size(); ++i)
            assert(mem.memRead(uint16_t(0x200 + i)) == (expected[i] | 0x80));
        assert(mem.memRead(uint16_t(0x200 + expected.size())) == 0x8D);
        assert(cpu.getAccumulator() == 0x8D && !card->interruptsEnabled());
    };
    for (int high : {0, 0x80}) {
        for (char code : {'/', ',', '.'}) {
            card->deviceSelectWrite(0, 0x40);
            call(11, uint8_t(high | code));
            const int hz = code == '/' ? 2048 : code == ',' ? 64 : 256;
            assert(card->tpRateHz() == hz && !card->interruptsEnabled());
            card->deviceSelectWrite(0, 0x40);
            call(11, uint8_t(high | '#'));
            assert(card->interruptsEnabled());
            read("05,06,09,14,37,42");
            assert(card->tpRateHz() == hz);
        }
    }
    // [C] Thunderware U9 v1.3. Text modes and the time-setting parser
    // are EPROM features. The fallback implements numeric reads only.
    if (dump) {
        call(11, 0xA5); read("\"SAT MAY  9  2:37:42 PM");
        call(11, 0xA6); read("\"SAT MAY  9 14:37:42");
        call(11, 0xBC); read(" SAT MAY  9 14:37:42");
        call(11, 0xBE); read(" SAT MAY  9  2:37:42 PM");
        call(11, 0xAF);
        assert(card->tpRateHz() == 2048);
        for (char ch : std::string("!12 2 24 11 22 33\r")) call(11, uint8_t(0x80 | ch));
        assert(card->tpRateHz() == 64);
    }
}

void testProDosClockCall()
{
    // 2026-05-09 14:37:42, a Saturday: "MM,DW,DD,HH,MN,SS" (TN ProDOS #1).
    auto fallback = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42,
                                           /*probeDump=*/false);
    assert(!fallback->romLayoutError());
    const std::string synth = runProDosClockCall(std::move(fallback));
    std::printf("  fallback ROM wrote \"%s\"\n", synth.c_str());
    assert(synth == "05,06,09,14,37,42");

    // The genuine EPROM, when present, must write the same digits — the
    // fallback is held to the firmware it stands in for.
    auto real = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    if (real->romFromDump()) {
        const std::string fw = runProDosClockCall(std::move(real));
        std::printf("  Thunderware EPROM wrote \"%s\"\n", fw.c_str());
        assert(fw == synth);
    }
}

// Helper: read one DATA_OUT bit and advance the chip by pulsing CLK.
// The chip's DATA_OUT is "live" (always the current LSB of the shift
// register), so the host samples BEFORE the CLK rising edge. The
// rising edge shifts the register one position right so the *next*
// call sees the next bit. This matches the loop in ProDOS's hardcoded
// ThunderClock driver: `LDA $C080,X ; ASL A ; ROR buf ; <pulse CLK>`.
uint8_t readBitThenAdvance(ClockCard& card, uint8_t baseline)
{
    const uint8_t bit = (card.deviceSelectRead(0) & 0x80) ? 1 : 0;
    card.deviceSelectWrite(0, baseline & ~kBitClk);    // CLK low (idempotent)
    card.deviceSelectWrite(0, baseline |  kBitClk);    // CLK rising → shift
    card.deviceSelectWrite(0, baseline & ~kBitClk);    // CLK back low
    return bit;
}

// Helper: read 8 bits LSB-first from the chip into one BCD byte.
uint8_t readByteLsbFirst(ClockCard& card, uint8_t baseline)
{
    uint8_t out = 0;
    for (int i = 0; i < 8; ++i) {
        const uint8_t bit = readBitThenAdvance(card, baseline);
        out = static_cast<uint8_t>(out | (bit << i));
    }
    return out;
}

// End-to-end of the read path: latch host time via STB+MODE_TIME_READ,
// shift out the time fields and check them against the fixed timestamp.
void testTimeReadProtocol()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);

    // Step 1: arm MODE_TIME_READ on C0/C1/C2 with STB still low.
    //   bits 3..5 = 011 → 0x18; STB = 0; CLK = 0.
    card->deviceSelectWrite(0, kModeTimeReadShifted);

    // Step 2: STB rising edge with mode=TIME_READ snapshots host time
    // into the 40-bit shift register.
    card->deviceSelectWrite(0, kModeTimeReadShifted | kBitStb);

    // Step 3: strobe MODE_SHIFT — CLK only shifts there, and DATA_OUT
    // only shows the register there (TIME_READ drives a 0.5 Hz pulse).
    // The card's firmware does exactly this at $C951: $18, then $08.
    card->deviceSelectWrite(0, kModeShiftShifted);
    card->deviceSelectWrite(0, kModeShiftShifted | kBitStb);
    const uint8_t baseline = kModeShiftShifted;        // STB low, CLK low
    card->deviceSelectWrite(0, baseline);

    // Step 4: clock out the 5 bytes the chip holds, LSB-first. 40-bit
    // register — no year byte (the shipped ThunderClock firmware reads
    // exactly 10 nibbles = 40 CLK pulses; see ClockCard's 40-bit note).
    const uint8_t sec    = readByteLsbFirst(*card, baseline);
    const uint8_t min    = readByteLsbFirst(*card, baseline);
    const uint8_t hour   = readByteLsbFirst(*card, baseline);
    const uint8_t day    = readByteLsbFirst(*card, baseline);
    const uint8_t mthDow = readByteLsbFirst(*card, baseline);

    // 2026-05-09 14:37:42 Saturday → BCD bytes:
    //   sec=$42, min=$37, hour=$14, day=$09.
    //   shiftReg[4] packs month (4-bit binary, NOT BCD) in the high
    //   nibble and day-of-week in the low nibble (MAME upd1990a.cpp:95).
    //   May=5, Saturday=6 → (5 << 4) | 6 = $56.
    assert(sec    == 0x42);
    assert(min    == 0x37);
    assert(hour   == 0x14);
    assert(day    == 0x09);
    assert(mthDow == 0x56);
}

// After all bits have been shifted out, further CLK pulses should keep
// reading zeros (the shift register has been emptied) and never hang or
// spin. This pins the safety of an over-long driver loop.
void testShiftDrainsToZero()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    card->deviceSelectWrite(0, kModeTimeReadShifted);
    card->deviceSelectWrite(0, kModeTimeReadShifted | kBitStb);
    card->deviceSelectWrite(0, kModeShiftShifted);
    card->deviceSelectWrite(0, kModeShiftShifted | kBitStb);
    const uint8_t baseline = kModeShiftShifted;
    card->deviceSelectWrite(0, baseline);

    // Shift out all 48 bits.
    for (int i = 0; i < 48; ++i) (void)readBitThenAdvance(*card, baseline);

    // Next 16 bits should all read zero — the register has drained.
    for (int i = 0; i < 16; ++i) {
        assert(readBitThenAdvance(*card, baseline) == 0);
    }
}

// Multiple STB pulses re-snapshot host time. The test injector returns
// the same time each call, so the bytes after a re-snapshot should
// match the bytes from the first snapshot.
void testStbRelatchesTime()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);

    auto readSeconds = [&]() -> uint8_t {
        card->deviceSelectWrite(0, kModeTimeReadShifted);
        card->deviceSelectWrite(0, kModeTimeReadShifted | kBitStb);
        card->deviceSelectWrite(0, kModeShiftShifted);
        card->deviceSelectWrite(0, kModeShiftShifted | kBitStb);
        const uint8_t baseline = kModeShiftShifted;
        card->deviceSelectWrite(0, baseline);
        return readByteLsbFirst(*card, baseline);
    };

    assert(readSeconds() == 0x42);
    // Drop STB, re-arm — should still read the same fixed timestamp.
    assert(readSeconds() == 0x42);
}

// Reads across $C0n0-$C0nF all mirror DATA OUT, TP and the request: only A3
// is decoded, for the request ([B] schematic, ClockCard.cpp). A fresh card's
// shift register is zero and its TP low.
void testDataOutMirrorOnAllDeviceSelectOffsets()
{
    ClockCard card(4);
    assert(card.deviceSelectRead(0)  == 0x00);
    assert(card.deviceSelectRead(1)  == 0x00);
    assert(card.deviceSelectRead(2)  == 0x00);
    assert(card.deviceSelectRead(15) == 0x00);
}

// MODE_TIME_SET round-trip: load 48 bits via DATA_IN + CLK in MODE_SHIFT,
// commit via STB rising edge with mode=TIME_SET, then read back through
// the normal TIME_READ path and confirm the bytes match. Pins both the
// DATA_IN → MSB-of-shiftReg[4] injection on CLK and the shiftReg →
// time-base commit on STB-in-TIME_SET (MAME `upd1990a.cpp:194-225`).
void testTimeSetRoundTrip()
{
    // The injector returns a fixed "host" time; the chip should layer
    // the user-set offset on top, so subsequent reads return the SET
    // bytes regardless of what the injector says.
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);

    // Desired set time: Dec-31 23:58:59 Sunday. BCD bytes shifted out
    // LSB-first: sec=$59, min=$58, hour=$23, day=$31,
    // mthDow = (12<<4) | 0 = $C0 (Sunday = day-of-week 0). NO year byte:
    // the uPD1990A(C) register is 40 bits (MAME upd1990a.cpp `max_shift`
    // is 5 for a non-4990A part), and the shipped ThunderClock firmware
    // clocks exactly 40 pulses — 10 nibbles over sec/min/hour/day/
    // month+dow. Driving 48 used to slide every field by one byte.
    //
    // The shift register's serial-out layout is byte0 → byte1 → ... →
    // byte5 (each byte LSB-first). The corresponding serial-in order
    // — what we need to drive on DATA_IN as we pulse CLK 48 times —
    // is the *reverse*: send byte4's MSB first, ... down to byte0's
    // LSB last. (Each CLK pulse injects DATA_IN into shiftReg[4]'s MSB
    // and shifts everything one bit right.)

    const uint8_t target[5] = {
        0x59, 0x58, 0x23, 0x31, 0xC0
    };
    constexpr uint8_t kModeTimeSetShifted = 0x02 << 3;     // C0/C1/C2 = 010

    // Latch MODE_SHIFT with an STB pulse: the chip only shifts in the
    // mode it LATCHED, and the mode bits alone latch nothing.
    card->deviceSelectWrite(0, kModeShiftShifted);
    card->deviceSelectWrite(0, kModeShiftShifted | kBitStb);
    card->deviceSelectWrite(0, kModeShiftShifted);

    // Clock 40 bits in. For position k in [0, 40), the bit value is
    // bit (k % 8) of target[(k/8)] — i.e. byte 0's LSB first, then
    // byte 0's bit 1, …, byte 5's MSB last. As each CLK pulse injects
    // DATA_IN at shiftReg[4]'s MSB and shifts right by one bit, the
    // bit that lands at shiftReg[0]'s LSB after 40 cycles is the one
    // that was clocked in FIRST. So clock byte 0 bit 0 first, byte 0
    // bit 1 next, …, byte 4 bit 7 last.
    for (int k = 0; k < 40; ++k) {
        const int byteIdx = k / 8;
        const int bitIdx  = k % 8;
        const uint8_t bit = (target[byteIdx] >> bitIdx) & 1;
        const uint8_t baseline =
            static_cast<uint8_t>(kModeShiftShifted | (bit ? kBitDataIn : 0));
        card->deviceSelectWrite(0, baseline);                 // CLK low
        card->deviceSelectWrite(0, baseline | kBitClk);       // CLK rising → shift
        card->deviceSelectWrite(0, baseline);                 // CLK back low
    }

    // Switch to MODE_TIME_SET and pulse STB to commit the shift register
    // to the chip's time base (MAME `upd1990a.cpp:194-225`).
    card->deviceSelectWrite(0, kModeTimeSetShifted);
    card->deviceSelectWrite(0, kModeTimeSetShifted | kBitStb);
    card->deviceSelectWrite(0, kModeTimeSetShifted);

    // Now read back via the standard TIME_READ path. The bytes should
    // match the target (the injector returns the same fixed timestamp
    // each call so the effective time stays pinned at our set value).
    card->deviceSelectWrite(0, kModeTimeReadShifted);
    card->deviceSelectWrite(0, kModeTimeReadShifted | kBitStb);
    card->deviceSelectWrite(0, kModeShiftShifted);
    card->deviceSelectWrite(0, kModeShiftShifted | kBitStb);
    const uint8_t baseline = kModeShiftShifted;
    card->deviceSelectWrite(0, baseline);

    const uint8_t got[5] = {
        readByteLsbFirst(*card, baseline),
        readByteLsbFirst(*card, baseline),
        readByteLsbFirst(*card, baseline),
        readByteLsbFirst(*card, baseline),
        readByteLsbFirst(*card, baseline),
    };

    // mktime normalises the input — DST and locale boundaries can
    // shift seconds by up to one hour. Assert the secondary fields
    // exactly (they don't move under normalisation), and let hour /
    // dow flex by one hour / one day.
    assert(got[0] == 0x59);              // seconds
    assert(got[1] == 0x58);              // minutes
    // hour might shift ±1 across DST, but for Dec 31 / May 9 the
    // injector pair sits comfortably outside any DST transition; we
    // still allow a window of ±1 to keep the test portable.
    assert(got[2] == 0x23);
    assert(got[3] == 0x31);              // day
    // mthDow: month (high nibble) must be 12. dow may be normalised by
    // mktime against the real Dec 31 1995 (Sunday → tm_wday=0). Either
    // value 0 or 0xC0 is acceptable.
    assert((got[4] & 0xF0) == 0xC0);
    // No year assertion: the chip has no year counter (40-bit register).
    // The weekday it was given is kept (testTimeSetKeepsWeekdayAndFeb29) —
    // ProDOS 2.4.3's driver derives the year from it.
}

// CLK shifts the register in MODE_SHIFT only (MAME `upd1990a.cpp:393`).
// POM2 used to shift in every mode; the card's firmware never relied on it
// (it strobes SHIFT before its first CLK, $C951). Clocking in TIME_READ
// must leave the latched time intact for the SHIFT that follows, and
// DATA_OUT there is the chip's 0.5 Hz pulse, not the register's LSB.
void testShiftOnlyInShiftMode()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    card->deviceSelectWrite(0, kModeTimeReadShifted);
    card->deviceSelectWrite(0, kModeTimeReadShifted | kBitStb);
    for (int i = 0; i < 4; ++i) {                 // CLK in TIME_READ: no shift
        card->deviceSelectWrite(0, kModeTimeReadShifted | kBitClk);
        card->deviceSelectWrite(0, kModeTimeReadShifted);
    }
    card->deviceSelectWrite(0, kModeShiftShifted | kBitStb);
    const uint8_t baseline = kModeShiftShifted;
    card->deviceSelectWrite(0, baseline);
    // Seconds $42 LSB-first: 0,1,0,0 — the first bits, not bits 4-7.
    assert(readBitThenAdvance(*card, baseline) == 0);
    assert(readBitThenAdvance(*card, baseline) == 1);
    assert(readBitThenAdvance(*card, baseline) == 0);
    assert(readBitThenAdvance(*card, baseline) == 0);

    // TIME_READ's DATA_OUT is a 0.5 Hz square wave: it flips once a second.
    card->deviceSelectWrite(0, kModeTimeReadShifted | kBitStb);
    const bool first = (card->deviceSelectRead(0) & 0x80) != 0;
    card->advanceCycles(1022727 / 2);
    assert(((card->deviceSelectRead(0) & 0x80) != 0) == first);
    card->advanceCycles(1022727 / 2 + 10);
    assert(((card->deviceSelectRead(0) & 0x80) != 0) != first &&
           "TIME_READ DATA_OUT toggles at 0.5 Hz");
}

// In Time Read the DATA OUT pin is the seconds' parity ([B] NEC uPD1990AC
// data sheet, 1983 NEC ICs for Consumer Use, p. 797: "DATA OUT terminal
// outputs the data of [LSB] ([LSB]=0.5 Hz)"; application note p. 1117: "LSB
// of the units of seconds (0.5 Hz) output is provided at DATA OUT terminal
// through the 40 Bit Shift Register" — page images). POM2 used MAME's
// toggle-on-entry ([D] upd1990a.cpp:296-304 @ mame0289), which put the
// opposite of the previous level on the pin, whatever the seconds.
std::tm fixedTime_2026_05_09_14_37_07()
{
    std::tm t = fixedTime_2026_05_09_14_37_42();
    t.tm_sec = 7;
    return t;
}

void testTimeReadDataOutIsSecondsLsb()
{
    for (const bool odd : { false, true }) {
        auto card = ClockCard::makeForTest(4, odd ? &fixedTime_2026_05_09_14_37_07
                                                  : &fixedTime_2026_05_09_14_37_42);
        card->deviceSelectWrite(0, kModeTimeReadShifted);
        card->deviceSelectWrite(0, kModeTimeReadShifted | kBitStb);
        assert(((card->deviceSelectRead(0) & 0x80) != 0) == odd &&
               "TIME_READ DATA_OUT starts at the latched seconds LSB");
        // The SHIFT that follows shows the same bit: the register's LSB.
        card->deviceSelectWrite(0, kModeShiftShifted | kBitStb);
        assert(((card->deviceSelectRead(0) & 0x80) != 0) == odd);
    }
    std::printf("TIME_READ DATA_OUT is the seconds' LSB: OK\n");
}

// ─── TP (Timing-Pulse) interrupt path ────────────────────────────────────
//
// The uPD1990AC's TP output toggles at a software-selectable rate; the
// ThunderClock+ gates it to the slot IRQ line via the $C0n0 bit-6 enable
// latch. These cases pin the rates (MAME `upd1990a.cpp:248-257`) and the
// card-level IRQ wiring (ThunderClock Plus manual ch. V).

constexpr uint8_t kBitIrqEnable = 0x40;

// One emulated second of CPU cycles (matches POM2_CPU_CLOCK_HZ).
constexpr int kCpuHz = 1022727;

// Latch a TP rate via STB and enable interrupts. `tpMode` is the raw
// C0/C1/C2 mode code (4=64Hz, 5=256Hz, 6=2048Hz; 7 is MODE_TEST on this
// part, not a rate — see testModeSevenIsTestNotTp4096 below).
void armTpInterrupts(ClockCard& card, uint8_t tpMode)
{
    const uint8_t modeShifted = static_cast<uint8_t>(tpMode << 3);
    card.deviceSelectWrite(0, modeShifted);              // set C0/C1/C2, STB low
    card.deviceSelectWrite(0, modeShifted | kBitStb);    // STB rising → program TP
    card.deviceSelectWrite(0, modeShifted);              // STB low
    card.deviceSelectRead(0);                            // STA $C080,Y's dummy read: re-arm
    card.deviceSelectWrite(0, kBitIrqEnable);            // $40 → enable IRQs
}

// Count IRQ assertions over `totalCycles`, clearing after each so the next
// TP edge re-asserts. Steps in small increments so each edge is observed.
int countIrqPulses(ClockCard& card, int totalCycles)
{
    constexpr int kStep = 64;     // < the shortest TP period (~250 cyc @ 4096Hz)
    int count = 0;
    for (int c = 0; c < totalCycles; c += kStep) {
        card.advanceCycles(kStep);
        if (card.slotIrqAsserted()) {
            ++count;
            card.deviceSelectRead(8);     // clear, then re-arm (manual C-2)
            card.deviceSelectRead(0);
        }
    }
    return count;
}

// Each TP rate produces ~rate IRQ pulses per emulated second.
void testTpRatesProduceExpectedPulseCounts()
{
    struct { uint8_t mode; int rateHz; } cases[] = {
        { 0x04,   64 }, { 0x05,  256 }, { 0x06, 2048 },
    };
    for (const auto& c : cases) {
        auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
        assert(card->tpRateHz() == 64);           // REGISTER_HOLD's TP from power-up
        armTpInterrupts(*card, c.mode);
        assert(card->tpRateHz() == c.rateHz);
        assert(card->interruptsEnabled());

        const int pulses = countIrqPulses(*card, kCpuHz);
        // Allow a small tolerance for cycle-budget rounding + step phasing.
        const int lo = c.rateHz - c.rateHz / 32 - 1;
        const int hi = c.rateHz + c.rateHz / 32 + 1;
        assert(pulses >= lo && pulses <= hi);
    }
}

// ...and the SAME counts to within ONE pulse per emulated second, on both
// video standards.
//
// The ±3 % tolerance above hid a systematic quantisation error. The TP
// half-period is `cpuClockHz / (2·rate)` — 249.69 cycles at 2048 Hz on an
// NTSC machine — and it used to be rounded to a whole 250 and subtracted at
// every toggle, so the residue was thrown away 4096 times a second instead of
// carried: measured **2045 pulses** against a nominal 2048 (-0.12 %, 4.5
// s/hour of drift). The chip's TP comes off its own 32.768 kHz crystal, so it
// is a real-time reference and that is the same defect class as the 0.7 % PAL
// error `setCpuClock` exists to fix. The accumulator is now Q8 (1/256 cycle).
void testTpRatesAreExactToOnePulse()
{
    struct { uint8_t mode; int rateHz; } cases[] = {
        { 0x00,   64 },   // REGISTER_HOLD also programs 64 Hz
        { 0x04,   64 }, { 0x05,  256 }, { 0x06, 2048 },
    };
    // NTSC and PAL: one 20280-cycle frame per 19.968 ms tick = 1015625 Hz.
    for (int cpuHz : { 1022727, 1015625 }) {
        for (const auto& c : cases) {
            auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
            card->setCpuClock(static_cast<double>(cpuHz));
            armTpInterrupts(*card, c.mode);
            assert(card->tpRateHz() == c.rateHz);
            const int pulses = countIrqPulses(*card, cpuHz);
            assert(pulses >= c.rateHz - 1 && pulses <= c.rateHz + 1);
        }
    }
}

// Menu pacing must leave both guest-visible oscillator phases untouched,
// while a hardware accelerator changes their CPU-cycle representation.
void testMachineClockOwnsOscillators()
{
    // Exact 250-cycle TP half-period makes the pending-edge assertion
    // independent of Q8 quantisation on either video standard.
    ClockCard timer(4);
    timer.setMachineCpuClock(1024000);
    armTpInterrupts(timer, 6);
    timer.advanceCycles(100);
    timer.setCpuClock(16384000);
    timer.setMachineCpuClock(4096000);
    timer.advanceCycles(599);
    assert(!timer.slotIrqAsserted());
    timer.advanceCycles(1);
    assert(timer.slotIrqAsserted());

    for (const int stock : {1022727, 1015625}) {
        auto reference = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
        auto paced = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
        for (ClockCard* card : {reference.get(), paced.get()}) {
            card->setMachineCpuClock(stock);
            armTpInterrupts(*card, 6);
            card->deviceSelectWrite(0, kModeTimeReadShifted | kBitIrqEnable);
            card->deviceSelectWrite(0, kModeTimeReadShifted | kBitStb | kBitIrqEnable);
            card->advanceCycles(123);
        }
        int edges = 0;
        for (int c = 0; c < stock; c += 61) {
            // The controller sends paced first, machine second. Once bound,
            // neither notification may perturb an unchanged machine clock.
            paced->setCpuClock(stock * ((c / 61) % 2 ? 4.0 : 0.37));
            paced->setMachineCpuClock(stock);
            reference->advanceCycles(61);
            paced->advanceCycles(61);
            assert(reference->slotIrqAsserted() == paced->slotIrqAsserted());
            if (paced->slotIrqAsserted()) {
                ++edges;
                for (ClockCard* card : {reference.get(), paced.get()})
                    card->deviceSelectRead(8);        // clear; the $C0n0 below re-arms
            }
            assert((reference->deviceSelectRead(0) & 0x80) ==
                   (paced->deviceSelectRead(0) & 0x80));
        }
        assert(edges >= 2047 && edges <= 2049);

        // Partway to DATA_OUT's next edge, change the hardware clock.
        ClockCard phase(4);
        phase.setMachineCpuClock(stock);
        phase.deviceSelectWrite(0, kModeTimeReadShifted);
        phase.deviceSelectWrite(0, kModeTimeReadShifted | kBitStb);
        const auto level = phase.deviceSelectRead(0) & 0x80;
        const int elapsed = stock / 3;
        phase.advanceCycles(elapsed);
        phase.setCpuClock(stock * 16.0); // paced 4x, hardware 4x
        phase.setMachineCpuClock(stock * 4.0);
        phase.advanceCycles((stock - elapsed) * 4 - 1);
        assert((phase.deviceSelectRead(0) & 0x80) == level);
        phase.advanceCycles(1);
        assert((phase.deviceSelectRead(0) & 0x80) != level);
        paced->setCpuClock(stock * 16.0);
        paced->setMachineCpuClock(stock * 4.0);
        const int acceleratedEdges = countIrqPulses(*paced, stock * 4);
        assert(acceleratedEdges >= 2047 && acceleratedEdges <= 2049);
        paced->setCpuClock(stock * 4.0);
        paced->setMachineCpuClock(stock);
        const int returnedEdges = countIrqPulses(*paced, stock);
        assert(returnedEdges >= 2047 && returnedEdges <= 2049);
    }
}

// Mode code 7 on the PARALLEL C0/C1/C2 field is MODE_TEST, not TP 4096 Hz.
//
// MAME `upd1990a.cpp:198-205` `stb_w`: `if (is_serial_mode()) m_c =
// m_shift_reg[6]; else { m_c = m_c_unlatched; if (m_c == 7) m_c =
// MODE_TEST; }`, and `is_serial_mode()` (`:63-67`) needs a TYPE_4990A —
// `a2thunderclock.cpp:94` fits a plain `UPD1990A(…, 32.768_kHz_XTAL)`.
// MODE_TP_4096HZ is enum 7 but MODE_TEST is enum 15 (`upd1990a.h:76-91`),
// so the ThunderClock+ can never select 4096 Hz. POM2 read code 7 as that
// rate and handed a guest 4096 IRQs/s the real card cannot produce.
//
// MODE_TEST itself leaves TP alone (`:344-359` never touches `m_timer_tp`)
// and makes a following SHIFT / TIME_READ latch put TP at XTAL/1024 = 32 Hz
// (`:240-242`, `:307-309`).
// 2026-11-30. TP comes off the uPD1990AC's own 32.768 kHz crystal ([B] NEC
// 1983 p. 792): a 2048 Hz pulse is 2048 per second of machine time whatever
// an accelerator does to the 6502, on either standard. The card counts it in
// standard-clock cycles, so its record does not depend on the accelerator: a
// detached card at the standard clock — a session's validator — writes it
// back byte for byte (the record used to hold a half-period in accelerated
// cycles, and the validator refused every such session), and a card rebuilt
// at the saved clock with it runs on in step with the original.
void testTpUnderAnAccelerator()
{
    for (const double stock : {1022727.0, 1015625.0}) {
        for (const double accel : {1.0, 3.5, 4000000.0 / stock, 0.4}) {
            const double cpu = stock * accel;
            auto clocked = [&](ClockCard& c, double hz) {
                c.setCpuClock(hz);
                c.setMachineCpuClock(hz);
                c.setStandardClock(stock);
            };
            ClockCard card(4), stockCard(4);
            clocked(card, cpu);
            clocked(stockCard, stock);
            armTpInterrupts(card, 6);
            armTpInterrupts(stockCard, 6);
            const int pulses = countIrqPulses(card, static_cast<int>(cpu));   // one second
            assert(pulses >= 2047 && pulses <= 2049);
            card.advanceCycles(12345);   // somewhere inside a period
            std::vector<uint8_t> blob, stockBlob;
            card.appendSnapshotState(blob);
            stockCard.appendSnapshotState(stockBlob);
            // The rate and its half-period (bytes 21-28) are the stock card's.
            assert(blob.size() >= 54 && std::equal(blob.begin() + 21, blob.begin() + 29, stockBlob.begin() + 21));
            // Only an accelerator leaves a carry: the record's last tail.
            assert(accel != 1.0 ? (blob.size() == 54 || blob.size() == 62) : blob.size() == 54);
            ClockCard validator(4);
            validator.setCpuClock(stock);
            validator.setStandardClock(stock);
            validator.loadSnapshotState(blob.data(), blob.size());
            std::vector<uint8_t> again;
            validator.appendSnapshotState(again);
            assert(again == blob);
            ClockCard twin(4);
            clocked(twin, cpu);
            twin.loadSnapshotState(blob.data(), blob.size());
            for (int c = 0; c < 400000; c += 7) {
                card.advanceCycles(7);
                twin.advanceCycles(7);
                assert(card.slotIrqAsserted() == twin.slotIrqAsserted());
                assert((card.deviceSelectRead(0) & 0xA0) == (twin.deviceSelectRead(0) & 0xA0));
            }
            std::vector<uint8_t> a, b;
            card.appendSnapshotState(a);
            twin.appendSnapshotState(b);
            assert(a == b);
        }
    }
}

void testModeSevenIsTestNotTp4096()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);

    // Start from a real rate so "leaves TP alone" is observable.
    armTpInterrupts(*card, 0x06);
    assert(card->tpRateHz() == 2048);
    assert(!card->testModeActive());

    // Latch code 7: test mode on, TP at 32 Hz ([B] NEC p. 1112) — NOT 4096 Hz.
    const uint8_t seven = static_cast<uint8_t>(0x07 << 3);
    card->deviceSelectWrite(0, seven);
    card->deviceSelectWrite(0, seven | kBitStb);
    card->deviceSelectWrite(0, seven);
    assert(card->testModeActive() && "code 7 must latch MODE_TEST");
    assert(card->tpRateHz() == 32 && "TP is the 32 Hz output under TEST");

    // A TIME_READ latch while in test mode drops TP to 32 Hz.
    const uint8_t timeRead = static_cast<uint8_t>(0x03 << 3);
    card->deviceSelectWrite(0, timeRead);
    card->deviceSelectWrite(0, timeRead | kBitStb);
    card->deviceSelectWrite(0, timeRead);
    assert(card->tpRateHz() == 32 && "32 Hz time pulse in testmode");
    assert(card->testModeActive() &&
           "TIME_READ does not clear test mode (MAME :210-219)");

    // ...and a TP-rate latch leaves test mode and restores a normal rate.
    const uint8_t tp256 = static_cast<uint8_t>(0x05 << 3);
    card->deviceSelectWrite(0, tp256);
    card->deviceSelectWrite(0, tp256 | kBitStb);
    card->deviceSelectWrite(0, tp256);
    assert(!card->testModeActive());
    assert(card->tpRateHz() == 256);

    // A bus RESET does not: the uPD1990AC has no reset pin and runs from its
    // own battery ([B] its data sheet, cited in ClockCard::onReset; POM2
    // cleared it until 2026-11-29). The next mode latch leaves test mode.
    card->deviceSelectWrite(0, seven);
    card->deviceSelectWrite(0, seven | kBitStb);
    assert(card->testModeActive());
    card->onReset();
    assert(card->testModeActive());
    card->deviceSelectWrite(0, tp256);
    card->deviceSelectWrite(0, tp256 | kBitStb);
    card->deviceSelectWrite(0, tp256);
    assert(!card->testModeActive());
}

// The TP rates are taps of one divider ([B] NEC p. 793): the same command again,
// sooner than a half-period, does not hold TP still.
void testRepeatedTpCommandKeepsPulsing()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    bool pulsed = false;
    for (int i = 0; i < 8; ++i) {
        armTpInterrupts(*card, 0x04);             // 64 Hz: 7 990 cycles a half-period
        card->advanceCycles(6000);
        pulsed |= card->slotIrqAsserted();
    }
    assert(pulsed);
}

// With interrupts disabled, TP still toggles internally but never pulls IRQ.
void testNoIrqWhenDisabled()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    // Latch 2048 Hz but do NOT write the $40 enable.
    const uint8_t modeShifted = 0x06 << 3;
    card->deviceSelectWrite(0, modeShifted);
    card->deviceSelectWrite(0, modeShifted | kBitStb);
    card->deviceSelectWrite(0, modeShifted);
    assert(card->tpRateHz() == 2048);
    assert(!card->interruptsEnabled());

    card->advanceCycles(kCpuHz);
    assert(!card->slotIrqAsserted());
    assert(!card->interruptPending());
}

// Writing bit-6-clear to $C0n0 (as the clock-read driver does) disables
// interrupts; a bare $40 write re-arms without disturbing the TP rate.
void testEnableLatchTracksBit6()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    armTpInterrupts(*card, 0x06);                 // 2048 Hz, enabled
    assert(card->interruptsEnabled());

    card->deviceSelectWrite(0, 0x00);             // bit 6 clear → disable
    assert(!card->interruptsEnabled());
    card->advanceCycles(kCpuHz);
    assert(!card->slotIrqAsserted());

    card->deviceSelectWrite(0, kBitIrqEnable);    // $40 → re-enable, rate intact
    assert(card->interruptsEnabled());
    assert(card->tpRateHz() == 2048);
    assert(countIrqPulses(*card, kCpuHz) > 1900);
}

// Bit 5 of a status read is the request. [B] Board schematic (ClockCard.cpp):
// a read with A3 = 0 and a write leave it pending; A3 = 1 clears it and holds
// it clear until a read with A3 = 0. Bit 6 is TP.
void testInterruptAssertedFlagBit5()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    armTpInterrupts(*card, 0x06);                 // 2048 Hz, enabled

    // Advance one full TP period (~500 cyc) so a pulse latches.
    card->advanceCycles(kCpuHz / 2048 + 4);
    assert(card->slotIrqAsserted());
    assert((card->deviceSelectRead(0) & 0x20) != 0);
    assert((card->deviceSelectRead(0) & 0x20) != 0 && "a poll clears nothing");
    card->deviceSelectWrite(0, kBitIrqEnable);
    card->deviceSelectWrite(4, 0x00);             // any offset: disables...
    assert(!card->interruptsEnabled());
    assert(card->slotIrqAsserted() && "a write clears nothing");
    card->deviceSelectWrite(0, kBitIrqEnable);

    assert((card->deviceSelectRead(8) & 0x20) != 0);   // sampled, then cleared
    assert(!card->slotIrqAsserted() && !card->interruptPending());
    card->advanceCycles(kCpuHz / 100);
    assert(!card->slotIrqAsserted() && "held clear until $C0n0 is read");
    card->deviceSelectRead(0);
    card->advanceCycles(kCpuHz / 2048 + 4);
    assert(card->slotIrqAsserted());

    uint8_t seen = 0;
    for (int i = 0; i < 40; ++i) {
        card->advanceCycles(64);
        seen |= (card->deviceSelectRead(0) & 0x40) ? 1 : 2;
    }
    assert(seen == 3 && "bit 6 follows TP");
}

// RESET must NOT lose a user-set time: the uPD1990AC on the ThunderClock+
// is battery-backed (two 1.5 V N cells, manual App. B; the chip's time counter keeps ticking
// across power-off — uPD1990AC datasheet V_BATT operation, and MAME
// `upd1990a.cpp` device_reset never touches the time counter). Only the
// interrupt hardware and TP timer react to a bus RESET (manual 5-2).
// Regression: onReset used to zero userOffsetActive/userOffsetSeconds, so
// every Ctrl-Reset forgot a TIME_SET.
void testResetPreservesSetTime()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);

    // Clock in a set time of 1995-12-31 23:58:59 (same target byte layout
    // as testTimeSetRoundTrip) and commit via STB in MODE_TIME_SET.
    // 40-bit register: 5 bytes, no year (see testTimeSetRoundTrip).
    const uint8_t target[5] = { 0x59, 0x58, 0x23, 0x31, 0xC0 };
    constexpr uint8_t kModeTimeSetShifted = 0x02 << 3;
    card->deviceSelectWrite(0, kModeShiftShifted);
    card->deviceSelectWrite(0, kModeShiftShifted | kBitStb);
    card->deviceSelectWrite(0, kModeShiftShifted);
    for (int k = 0; k < 40; ++k) {
        const uint8_t bit = (target[k / 8] >> (k % 8)) & 1;
        const uint8_t baseline =
            static_cast<uint8_t>(kModeShiftShifted | (bit ? kBitDataIn : 0));
        card->deviceSelectWrite(0, baseline);
        card->deviceSelectWrite(0, baseline | kBitClk);
        card->deviceSelectWrite(0, baseline);
    }
    card->deviceSelectWrite(0, kModeTimeSetShifted);
    card->deviceSelectWrite(0, kModeTimeSetShifted | kBitStb);
    card->deviceSelectWrite(0, kModeTimeSetShifted);

    // Bus RESET (Ctrl-Reset / profile switch).
    card->onReset();

    // Read back through the normal TIME_READ path — the set time survives.
    card->deviceSelectWrite(0, kModeTimeReadShifted);
    card->deviceSelectWrite(0, kModeTimeReadShifted | kBitStb);
    card->deviceSelectWrite(0, kModeShiftShifted);
    card->deviceSelectWrite(0, kModeShiftShifted | kBitStb);
    const uint8_t baseline = kModeShiftShifted;
    card->deviceSelectWrite(0, baseline);
    const uint8_t sec = readByteLsbFirst(*card, baseline);
    const uint8_t min = readByteLsbFirst(*card, baseline);
    assert(sec == 0x59);
    assert(min == 0x58);
    // Skip hour (DST-flexible), then pin day + month — the set time
    // survived the bus RESET. No year byte on this chip (40-bit).
    (void)readByteLsbFirst(*card, baseline);    // hour
    assert(readByteLsbFirst(*card, baseline) == 0x31);          // day
    assert((readByteLsbFirst(*card, baseline) & 0xF0) == 0xC0); // month=12
}

// ── Audit parite-upd1990a-2026-11-01, constats 1-3 ────────────────────
//
// A host clock the test moves by hand: 2026-05-09 14:37:42 + gHostAdvance s.
long gHostAdvance = 0;
std::tm movableHost()
{
    std::tm t = fixedTime_2026_05_09_14_37_42();
    t.tm_isdst = -1;
    std::time_t base = std::mktime(&t);
    base += gHostAdvance;
    return *std::localtime(&base);   // single-threaded test: portable
}

void strobe(ClockCard& card, uint8_t mode)
{
    const uint8_t m = static_cast<uint8_t>(mode << 3);
    card.deviceSelectWrite(0, m);
    card.deviceSelectWrite(0, m | kBitStb);
    card.deviceSelectWrite(0, m);
}

// SHIFT, 40 bits in, TIME SET — the firmware's `!` path ($C8CF, $C91D),
// with no group-0 command after it (the firmware sends none).
void timeSet(ClockCard& card, const uint8_t (&b)[5])
{
    strobe(card, 0x01);
    for (int k = 0; k < 40; ++k) {
        const uint8_t bit = (b[k / 8] >> (k % 8)) & 1;
        const uint8_t base =
            static_cast<uint8_t>(kModeShiftShifted | (bit ? kBitDataIn : 0));
        card.deviceSelectWrite(0, base);
        card.deviceSelectWrite(0, base | kBitClk);
        card.deviceSelectWrite(0, base);
    }
    strobe(card, 0x02);
}

// TIME READ then SHIFT, 40 bits out — the firmware's read ($C951).
void timeRead(ClockCard& card, uint8_t (&out)[5])
{
    strobe(card, 0x03);
    strobe(card, 0x01);
    for (auto& b : out) b = readByteLsbFirst(card, kModeShiftShifted);
}

// Constat 1. NEC p. 797: Time Set "hold[s] the Time Counter. By setting
// other command of group "0", the Time Counter is released". The manual's
// p. 2-10 example, then 600 s with no read: the read returns the SET time.
void testTimeSetHoldsTheCounter()
{
    gHostAdvance = 0;
    auto card = ClockCard::makeForTest(4, &movableHost);
    const uint8_t set[5] = { 0x30, 0x08, 0x14, 0x07, 0x34 };   // !03 4 07 14 08 30
    timeSet(*card, set);
    gHostAdvance = 600;
    uint8_t got[5];
    timeRead(*card, got);                    // TIME READ releases the hold
    std::printf("  held 600 s → %02X,%02X,%02X,%02X,%02X\n",
                got[4], got[3], got[2], got[1], got[0]);
    assert(got[0] == 0x30 && got[1] == 0x08 && got[2] == 0x14 &&
           "Time Set holds the counter until the next group-0 command");
    // Released by that read: the clock runs from there.
    gHostAdvance = 660;
    timeRead(*card, got);
    assert(got[0] == 0x30 && got[1] == 0x09 && got[2] == 0x14 &&
           "the counter runs once a group-0 command released it");
    gHostAdvance = 0;
}

// Constat 2. NEC p. 792: the chip "counts independently the month, date,
// day of the week …"; p. 795: "it is possible to set calendar FEB. 29".
// Host year 2026: 7 March is a Saturday, and there is no 29 February.
void testTimeSetKeepsWeekdayAndFeb29()
{
    gHostAdvance = 0;
    auto card = ClockCard::makeForTest(4, &movableHost);
    const uint8_t thu[5] = { 0x30, 0x08, 0x14, 0x07, 0x34 };   // Thu 7 March
    timeSet(*card, thu);
    uint8_t got[5];
    timeRead(*card, got);
    std::printf("  set Thu 7 Mar → %02X (month<<4 | dow), day %02X\n", got[4], got[3]);
    assert(got[4] == 0x34 && got[3] == 0x07 &&
           "the written day of week reads back (not the host year's Saturday)");

    const uint8_t feb29[5] = { 0x00, 0x00, 0x12, 0x29, 0x20 }; // Sun 29 Feb 12:00
    timeSet(*card, feb29);
    timeRead(*card, got);
    std::printf("  set Sun 29 Feb → %02X, day %02X\n", got[4], got[3]);
    assert(got[3] == 0x29 && got[4] == 0x20 &&
           "a set 29 February reads back, not 1 March");
    // …and the weekday counts on with the date: 24 h later, Mon 1 March.
    gHostAdvance = 24 * 3600;
    timeRead(*card, got);
    assert(got[3] == 0x01 && got[4] == 0x31 && got[2] == 0x12);
    gHostAdvance = 0;
}

// Constat 3. NEC p. 796: "the command of the group "0" ("1") can change the
// group "0" ("1") function mode only"; p. 797: Register Hold sets TP to
// 64 Hz only "When TEST MODE is released by Register Hold MODE [000]".
void testRegisterHoldLeavesTp()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    armTpInterrupts(*card, 0x06);                         // TP = 2048 Hz
    assert(card->tpRateHz() == 2048);
    strobe(*card, 0x00);                                  // Register Hold
    card->deviceSelectWrite(0, 0x40);   // the $00 writes disarmed IRQs; re-arm, no STB
    assert(card->tpRateHz() == 2048 && "a group-0 Hold does not touch TP");
    assert(countIrqPulses(*card, static_cast<int>(POM2_CPU_CLOCK_HZ / 8)) >= 250 &&
           "still 2048 interrupts/s after Register Hold");
    strobe(*card, 0x07);                                  // TEST
    strobe(*card, 0x00);                                  // Hold releases TEST
    assert(!card->testModeActive() && card->tpRateHz() == 64 &&
           "Hold out of TEST gives TP = 64 Hz (NEC p. 797)");
}

// [B] NEC p. 796: "Groups "0" and "1" hold their functions independently".
// One latch for both (MAME's, POM2's until 2026-12-23) let a TP command
// between SHIFT and the first CLK stop the register, and one after Register
// Hold stop DATA OUT. p. 798: TIME SET under TEST gives TP = 32 Hz.
void testCommandGroupsAreIndependent()
{
    uint8_t want[5], got[5];
    auto plain = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    timeRead(*plain, want);
    for (const uint8_t group1 : { 0x05, 0x07 }) {          // TP 256 Hz, TEST
        auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
        strobe(*card, 0x03);
        strobe(*card, 0x01);
        strobe(*card, group1);
        for (auto& b : got) b = readByteLsbFirst(*card, kModeShiftShifted);
        for (int i = 0; i < 5; ++i)
            assert(got[i] == want[i] && "a group-1 command must not stop the shift");
    }

    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    strobe(*card, 0x00);                                    // Register Hold
    strobe(*card, 0x05);                                    // TP = 256 Hz
    assert(card->tpRateHz() == 256);
    int edges = 0;
    bool last = (card->deviceSelectRead(0) & 0x80) != 0;
    for (int i = 0; i < 300; ++i) {                         // 3 s
        card->advanceCycles(kCpuHz / 100);
        const bool now = (card->deviceSelectRead(0) & 0x80) != 0;
        edges += now != last;
        last = now;
    }
    assert(edges >= 5 && edges <= 7 && "Hold keeps 1 Hz on DATA OUT");

    strobe(*card, 0x07);                                    // TEST
    strobe(*card, 0x02);                                    // TIME SET
    assert(card->testModeActive() && card->tpRateHz() == 32);
    {   // A session keeps TEST; Register Hold then gives 64 Hz ([B] NEC p. 797).
        std::vector<uint8_t> blob;
        card->appendSnapshotState(blob);
        auto back = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
        back->loadSnapshotState(blob.data(), blob.size());
        assert(back->testModeActive());
        strobe(*back, 0x00);
        assert(!back->testModeActive() && back->tpRateHz() == 64);
    }

    // TIME READ then TEST: 0.5 Hz becomes 512 Hz without a jump of the pin.
    strobe(*card, 0x05);                                    // leaves TEST
    strobe(*card, 0x03);
    card->advanceCycles(kCpuHz * 5 / 2);
    last = (card->deviceSelectRead(0) & 0x80) != 0;
    strobe(*card, 0x07);
    assert(((card->deviceSelectRead(0) & 0x80) != 0) == last);

    // A record written with the single latch can hold a group-1 code there:
    // it loads, comes back as saved, and the next group-0 command acts.
    std::vector<uint8_t> blob, again;
    card->appendSnapshotState(blob);
    const std::size_t modeAt = 4 + 6 + 1;                   // magic, shiftReg, prevWrite
    assert(blob[modeAt] == 0x03);
    blob[modeAt] = 0x05;
    auto old = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    old->loadSnapshotState(blob.data(), blob.size());
    old->appendSnapshotState(again);
    assert(again == blob && "an old record loads as it was written");
    timeRead(*card, want);      // the TIME SET above moved this card's clock
    timeRead(*old, got);
    for (int i = 0; i < 5; ++i) assert(got[i] == want[i]);
}

// RESET disables the card's interrupts (manual 5-2 point 2) but not the
// battery-backed chip: TP keeps its rate, and enabling interrupts again —
// with no STB, as A2osX's `$60` does — brings the ticks straight back.
void testResetStopsIrqButNotTp()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    armTpInterrupts(*card, 0x06);
    card->advanceCycles(kCpuHz / 2048 + 4);
    assert(card->slotIrqAsserted());

    card->onReset();
    assert(!card->interruptsEnabled());
    assert(!card->slotIrqAsserted());
    assert(card->tpRateHz() == 2048);
    card->advanceCycles(kCpuHz);
    assert(!card->slotIrqAsserted());             // disabled → no request

    // RESET holds the request clear until a read with A3 = 0: an absolute STA
    // has none (manual p. 5-2 forbids it), STA $C080,Y makes one.
    card->deviceSelectWrite(0x0, 0x60);
    card->advanceCycles(kCpuHz);
    assert(!card->slotIrqAsserted());
    card->deviceSelectRead(0x0);
    card->deviceSelectWrite(0x0, 0x60);           // enable + C2, no STB
    assert(card->tpRateHz() == 2048);             // C lines not latched
    assert(countIrqPulses(*card, kCpuHz) > 2000);
}

// A fresh card's chip sits in REGISTER_HOLD with TP at 64 Hz, so a guest
// that only enables interrupts gets 64 ticks a second.
void testFreshCardTicksAt64HzOnEnable()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    card->onReset();                              // as the bus does at boot
    card->deviceSelectRead(0x0);                  // STA $C080,Y's dummy read
    card->deviceSelectWrite(0x0, 0x60);
    const int pulses = countIrqPulses(*card, kCpuHz);
    assert(pulses >= 62 && pulses <= 66);
}

}  // namespace

// ── /IOSTB is claimed only with the 2 KB EPROM ────────────────────────────
// (bug hunt #9.) `takesC800()` answered true unconditionally, but the
// synthetic ROM and the 256-byte slot-ROM-only dump both leave the
// expansion window empty ($FF), so a dump-less ThunderClock in a lower slot
// latched $C800-$CFFF first-one-wins and starved the card that really
// serves it. The window claim must follow the EPROM.
void testC800ClaimFollowsTheEprom()
{
    // In the tree, with the shipped dump: the claim matches what the window
    // actually serves.
    {
        auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
        bool serves = false;
        for (int i = 0; i < 0x800 && !serves; ++i)
            serves = card->expansionRomRead(static_cast<uint16_t>(i)) != 0xFF;
        assert(card->takesC800() == serves &&
               "the /IOSTB claim must match whether the window serves bytes");
    }
    // Without a dump: synthetic ROM, empty window, no claim.
    {
        auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42,
                                           /*probeDump=*/false);
        assert(!card->romFromDump());
        assert(card->expansionRomRead(0) == 0xFF);
        assert(!card->takesC800() &&
               "a ThunderClock with no EPROM must not latch $C800");
    }
    std::printf("  ok: the $C800 claim follows the EPROM\n");
}

// The held-clear state travels in the record's request byte: 0 for the state
// RESET leaves and for an armed card with interrupts on, which 1.3.3 reads, 2
// for the two others.
void testHeldClearSurvivesSnapshot()
{
    auto a = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    armTpInterrupts(*a, 0x06);
    std::vector<uint8_t> armed, held;
    a->appendSnapshotState(armed);
    a->deviceSelectRead(8);
    a->appendSnapshotState(held);
    assert(armed.size() == 54 && held.size() == 54 && armed[35] == 0 && held[35] == 2);
    auto b = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    b->loadSnapshotState(held.data(), held.size());
    assert(countIrqPulses(*b, kCpuHz / 10) == 0);
    b->loadSnapshotState(armed.data(), armed.size());
    assert(countIrqPulses(*b, kCpuHz) > 1900);

    // Interrupts off: a fresh card writes 0, a polled one 2, and each comes
    // back as it was: enabling without a read of $C0n0 ticks only if armed.
    for (const bool polled : { false, true }) {
        auto c = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
        if (polled) (void)c->deviceSelectRead(0);
        std::vector<uint8_t> off, again;
        c->appendSnapshotState(off);
        assert(off[34] == 0 && off[35] == (polled ? 2 : 0));
        b->loadSnapshotState(off.data(), off.size());
        b->appendSnapshotState(again);
        assert(again == off);
        b->deviceSelectWrite(0, 0x40);
        assert((countIrqPulses(*b, kCpuHz) > 0) == polled);
    }
}

// [B] NEC application note p. 1116: Hold's 1 Hz comes off the divider that
// clocks the time counter, so strobing Hold again does not move the pin.
void testHoldStrobeKeepsThePhase()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    strobe(*card, 0x00);
    int edges = 0;
    bool last = (card->deviceSelectRead(0) & 0x80) != 0;
    for (int i = 0; i < 30; ++i) {                          // 3 s
        card->advanceCycles(kCpuHz / 10);
        strobe(*card, 0x00);
        const bool now = (card->deviceSelectRead(0) & 0x80) != 0;
        edges += now != last;
        last = now;
    }
    assert(edges >= 5 && edges <= 7);
}

// DATA_OUT's free-running pulse travels with a snapshot (bug hunt
// 2026-11-01 round 4). It used to restart at the restore: the 1 Hz square
// wave of REGISTER_HOLD came back half a period out, so a guest polling it
// across a rewind saw another timeline than the one recorded.
void testDataOutPhaseSurvivesSnapshot()
{
    ClockCard a(4);
    a.deviceSelectWrite(0, 0x00);          // REGISTER_HOLD (mode 0), STB low
    a.deviceSelectWrite(0, kBitStb);       // STB rising: the pulse starts
    const int cyclesPerSecond = 1022727;
    a.advanceCycles(cyclesPerSecond * 6 / 10);
    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    ClockCard b(4);
    b.loadSnapshotState(blob.data(), blob.size());
    for (int step = 0; step < 6; ++step) {
        a.advanceCycles(cyclesPerSecond / 5);
        b.advanceCycles(cyclesPerSecond / 5);
        assert((a.deviceSelectRead(0) & 0x80) == (b.deviceSelectRead(0) & 0x80) &&
               "DATA_OUT's phase did not survive the snapshot");
    }
}

// A crafted record's offset and held time are bounded before the signed
// arithmetic that uses them (bug hunt 2026-12-17): the card comes back with
// the host's time instead of overflowing.
void testCraftedOffsetsAreDropped()
{
    auto card = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    std::vector<uint8_t> blob;
    card->appendSnapshotState(blob);
    const std::size_t active = 4 + 6 + 2;            // magic, shiftReg, prevWrite, lastMode
    blob[active] = 1;
    for (int i = 0; i < 8; ++i) blob[active + 1 + i] = i == 7 ? 0x7F : 0xFF;
    const std::size_t heldAt = active + 1 + 8 + 12 + 3;
    assert(blob.size() >= heldAt + 9);
    blob[heldAt] = 1;
    for (int i = 0; i < 8; ++i) blob[heldAt + 1 + i] = i == 7 ? 0x80 : 0x00;
    auto twin = ClockCard::makeForTest(4, &fixedTime_2026_05_09_14_37_42);
    twin->loadSnapshotState(blob.data(), blob.size());
    std::vector<uint8_t> again;
    twin->appendSnapshotState(again);
    assert(again[active] == 0 && "the absurd offset is dropped");
    for (int i = 0; i < 8; ++i) assert(again[active + 1 + i] == 0);
    assert(again[heldAt] == 0 && "the absurd held time is dropped");
}

int main()
{
    testCraftedOffsetsAreDropped();
    testHeldClearSurvivesSnapshot();
    testHoldStrobeKeepsThePhase();
    testDataOutPhaseSurvivesSnapshot();
    std::printf("DATA_OUT pulse phase survives a snapshot: OK\n");
    testC800ClaimFollowsTheEprom();
    testSignature();
    std::printf("ProDOS detection signature: OK\n");

    testProDosClockCall();
    testFirmwareInterface(true, 4);
    for (int slot : {1, 4, 7}) testFirmwareInterface(false, slot);
    std::printf("ProDOS clock call (JSR $Cn0B / $Cn08 → $200): OK\n");

    testTimeReadProtocol();
    std::printf("uPD1990AC time-read protocol round-trip: OK\n");

    testShiftDrainsToZero();
    std::printf("Shift register drains to zero: OK\n");

    testStbRelatchesTime();
    std::printf("STB rising-edge relatches time: OK\n");

    testDataOutMirrorOnAllDeviceSelectOffsets();
    std::printf("DATA_OUT mirrored across $C0n0-$C0nF: OK\n");

    testTimeSetRoundTrip();
    std::printf("MODE_TIME_SET round-trip (DATA_IN → shift → STB+SET → read): OK\n");

    testShiftOnlyInShiftMode();
    std::printf("CLK shifts in MODE_SHIFT only: OK\n");
    testTimeReadDataOutIsSecondsLsb();

    testTpRatesProduceExpectedPulseCounts();

    testTpRatesAreExactToOnePulse();
    testMachineClockOwnsOscillators();
    std::printf("TP rates 64/256/2048 Hz → IRQ pulse counts: OK\n");
    testTpUnderAnAccelerator();
    std::printf("TP counted on the standard clock: same record under any accelerator: OK\n");

    testCommandGroupsAreIndependent();
    std::printf("Command groups 0 and 1 latch independently: OK\n");
    testModeSevenIsTestNotTp4096();
    std::printf("Mode code 7 is MODE_TEST on the parallel part: OK\n");

    testRepeatedTpCommandKeepsPulsing();
    testNoIrqWhenDisabled();
    std::printf("TP toggles but no IRQ while disabled: OK\n");

    testEnableLatchTracksBit6();
    std::printf("$C0n0 bit-6 enable latch (disable/re-arm): OK\n");

    testInterruptAssertedFlagBit5();
    std::printf("Read $C0n0 bit 5 interrupt-asserted flag + clear: OK\n");

    testResetPreservesSetTime();
    std::printf("RESET preserves battery-backed set time: OK\n");

    testTimeSetHoldsTheCounter();
    std::printf("Time Set holds the counter until a group-0 command: OK\n");
    testTimeSetKeepsWeekdayAndFeb29();
    std::printf("Time Set keeps the written weekday and 29 February: OK\n");
    testRegisterHoldLeavesTp();
    std::printf("Register Hold leaves TP alone outside TEST: OK\n");

    testResetStopsIrqButNotTp();
    testFreshCardTicksAt64HzOnEnable();
    std::printf("RESET preserves TP and disables interrupts: OK\n");

    std::printf("clock_card_smoke OK\n");
    return 0;
}
