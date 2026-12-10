// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

// cassette_records — reading a program tape's records off its pulse train
// (CassetteRecords.h), the way the Monitor's READ does.
//
// The pulse trains are built from [B] the Reference Manual's frequencies and
// [C] the Monitor WRITE routine's layout (encodeRecords), then disturbed: a
// real tape's halves are not the nominal lengths, and a WAV's edges land on
// sample boundaries. The end-to-end case, a tape the //e ROM itself SAVEs
// and LOADs, needs the firmware and lives in libretro_module.

#include "CassetteRecords.h"

#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

namespace {

int g_fail = 0;
#define CHECK(cond) do { if (!(cond)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    ++g_fail; } } while (0)

namespace tape = pom2::cassette;
constexpr double kHz = 1022727.0;   // the tape file timebase (CassetteDevice.h)

std::vector<uint8_t> program(std::size_t n, uint32_t seed)
{
    std::mt19937 rng(seed);
    std::vector<uint8_t> v(n);
    for (auto& b : v) b = uint8_t(rng());
    return v;
}

void jitter(std::vector<uint32_t>& halves, double fraction, uint32_t seed)
{
    std::mt19937 rng(seed);
    std::uniform_real_distribution<double> d(1.0 - fraction, 1.0 + fraction);
    for (auto& h : halves) h = uint32_t(h * d(rng));
}

void testIntegerBasic()
{
    const auto body = program(1234, 1);
    const std::vector<uint8_t> header = {uint8_t(body.size()), uint8_t(body.size() >> 8)};
    auto halves = tape::encodeRecords({header, body}, kHz);
    jitter(halves, 0.15, 2);
    const auto recs = tape::decodeRecords(halves, kHz);
    CHECK(recs.size() == 2);
    if (recs.size() != 2) return;
    CHECK(recs[0].bytes == header && recs[0].checksumOk);
    CHECK(recs[1].bytes == body && recs[1].checksumOk);
    CHECK(tape::classify(recs) == tape::TapeKind::IntegerBasic);
}

void testApplesoft()
{
    const auto body = program(5000, 3);
    const std::vector<uint8_t> header = {uint8_t(body.size()), uint8_t(body.size() >> 8), 0x00};
    auto halves = tape::encodeRecords({header, body}, kHz, 4000);
    jitter(halves, 0.10, 4);
    const auto recs = tape::decodeRecords(halves, kHz);
    CHECK(recs.size() == 2);
    CHECK(tape::classify(recs) == tape::TapeKind::Applesoft);
    if (recs.size() == 2) CHECK(recs[1].bytes == body && recs[1].checksumOk);
}

void testMemoryDump()
{
    const auto dump = program(2048, 5);
    const auto recs = tape::decodeRecords(tape::encodeRecords({dump}, kHz), kHz);
    CHECK(recs.size() == 1 && recs[0].bytes == dump && recs[0].checksumOk);
    CHECK(tape::classify(recs) == tape::TapeKind::Binary);
}

void testIncompleteRecord()
{
    // $BD looks like the checksum of $42, but the tape continues into the
    // next byte and ends before completing it.
    auto halves = tape::encodeRecords({{0x42, 0xBD, 0x00}}, kHz);
    halves.resize(1500 + 2 + 16 * 2 + 2);
    const auto recs = tape::decodeRecords(halves, kHz);
    CHECK(recs.size() == 1);
    if (recs.size() == 1) {
        CHECK(recs[0].bytes == std::vector<uint8_t>{0x42});
        CHECK(!recs[0].checksumOk);
    }
}

void testBadProgramChecksum()
{
    for (const auto& header : {std::vector<uint8_t>{0x10, 0x00},
                               std::vector<uint8_t>{0x10, 0x00, 0x55}}) {
        auto halves = tape::encodeRecords({header, program(16, 7)}, kHz);
        const std::size_t bodyStart = 2 * (1500 + 2) + 16 * (header.size() + 1) + 2;
        const uint32_t flipped = halves[bodyStart] > 400 ? 256 : 511;
        halves[bodyStart] = halves[bodyStart + 1] = flipped;
        const auto recs = tape::decodeRecords(halves, kHz);
        CHECK(recs.size() == 2);
        if (recs.size() != 2) continue;
        CHECK(recs[0].checksumOk && !recs[1].checksumOk);
        CHECK(tape::classify(recs) == tape::TapeKind::UnverifiedBasic);
    }
}

void testBasicHeaderLength()
{
    const auto body = program(16, 5);
    for (auto header : {std::vector<uint8_t>{17, 0}, std::vector<uint8_t>{17, 0, 0}}) {
        const auto records = tape::decodeRecords(tape::encodeRecords({header, body}, kHz), kHz);
        CHECK(records.size() == 2 && records.front().checksumOk && records.back().checksumOk);
        CHECK(tape::classify(records) == tape::TapeKind::UnverifiedBasic);
        for (const uint8_t declared : {15, 16}) {
            header[0] = declared;
            const auto valid = tape::decodeRecords(tape::encodeRecords({header, body}, kHz), kHz);
            CHECK(tape::classify(valid) == (header.size() == 2 ? tape::TapeKind::IntegerBasic
                                                              : tape::TapeKind::Applesoft));
        }
    }
}

void testBadChecksumAndNoise()
{
    const std::vector<uint8_t> header = {0x10, 0x00};
    auto halves = tape::encodeRecords({header, program(16, 6)}, kHz);
    // Flip one bit of the first record's first data byte: its two halves
    // after the 1500 header halves and the 2 sync halves.
    const std::size_t at = 1500 + 2;
    const uint32_t zero = halves[at] < 400 ? halves[at] : 256, one = 511;
    const bool wasOne = halves[at] > 400;
    halves[at] = halves[at + 1] = wasOne ? zero : one;
    const auto recs = tape::decodeRecords(halves, kHz);
    CHECK(recs.size() == 2 && !recs[0].checksumOk);
    // A checksum failure on the header record is not taken for BASIC.
    CHECK(tape::classify(recs) == tape::TapeKind::Binary);

    // Silence, a header without data, a short burst: no record.
    CHECK(tape::decodeRecords({}, kHz).empty());
    CHECK(tape::classify({}) == tape::TapeKind::Empty);
    std::vector<uint32_t> toneOnly(3000, 664);
    CHECK(tape::decodeRecords(toneOnly, kHz).empty());
    CHECK(tape::decodeRecords(std::vector<uint32_t>(50, 256), kHz).empty());
}

// [C] Monitor ROM RDBIT $FCFD (13 cycles a sample) / RDBYTE LDY #$3A: a
// detected full cycle of 806 cycles is a 0 and 819 a 1, ~0.79-0.80 ms —
// not the 0.75 ms midpoint between a 0 and a 1 (CassetteRecords.cpp). A
// cycle in between reads as the Monitor reads it: 0.77 ms a 0, 0.83 ms a 1.
void testRomBitBoundary()
{
    const std::vector<uint8_t> data = {0x00};   // eight 0 bits; checksum $FF, eight 1 bits
    auto halves = tape::encodeRecords({data}, kHz);
    const std::size_t first = 1500 + 2;
    const auto at = [](double us) { return uint32_t(us * kHz / 1e6 + 0.5); };
    for (std::size_t k = 0; k < 16; ++k) {
        const bool one = k >= 8;
        halves[first + 2 * k] = halves[first + 2 * k + 1] = one ? at(415) : at(385);
    }
    const auto recs = tape::decodeRecords(halves, kHz);
    CHECK(recs.size() == 1);
    if (recs.size() == 1) CHECK(recs[0].bytes == data && recs[0].checksumOk);
}

} // namespace

int main()
{
    testRomBitBoundary();
    testIntegerBasic();
    testApplesoft();
    testMemoryDump();
    testBadChecksumAndNoise();
    testIncompleteRecord();
    testBadProgramChecksum();
    testBasicHeaderLength();
    if (g_fail) {
        std::fprintf(stderr, "cassette_records: %d check(s) failed\n", g_fail);
        return 1;
    }
    std::puts("cassette_records: all checks passed");
    return 0;
}
