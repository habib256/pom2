// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
// SPDX-License-Identifier: GPL-3.0-or-later

#include "CassetteRecords.h"

#include <cmath>

namespace pom2::cassette {
namespace {

// Half-cycle lengths in µs. [B] W. Gayler, The Apple II Circuit Description
// (Sams 1983) pp. 93-96, read from a transcription: header half-cycles of
// 650 µs (770 Hz), sync 200 then 250 µs, "within 2% of measured values";
// the Reference Manual (1979) listing, read from OCR: 650 / 250 ('0') /
// 500 ('1') µs. [C] Monitor ROM $FCC9-$FCEB in cycles (the listing's µs
// are these counts, rounded): header 652, sync 195 + 250, '0' 253 + 250,
// '1' 503 + 500.
constexpr double kZeroHalfUs = 250.0, kOneHalfUs = 500.0, kHeaderHalfUs = 649.0;
constexpr double kSyncFirstUs = 200.0, kSyncSecondUs = 250.0;

// The 0/1 boundary is the Monitor's own. [C] Monitor ROM $FCFD-$FD04 (dump;
// the same bytes in the ][, ][+ and unenhanced //e ROMs): RDBIT is DEY /
// LDA $C060 / EOR $2F / BPL, 13 cycles a sample, its taken BPL crossing
// from $FD05 back to $FCFD; [B] Gayler pp. 93-96 (transcription): "scan bit 7
// at location $C060 every 12.8 microseconds". RDBYTE reloads Y = $3A and
// CPY #$80 sets the carry when Y wraps, so a detected full cycle of
// 52 + 13·N cycles is a 1 from N = 59: 806 cycles a 0, 819 a 1 (READ's
// $3B / $35 reloads land within 13 cycles of it). 812 cycles at the NTSC
// 1.0227 MHz = 0.794 ms (0.800 ms on PAL), ABOVE the 750 µs midpoint
// between a 0 and a 1 that this decoder used until 2026-12-10: a cycle of
// 0.75-0.79 ms read 1 here and 0 on the machine. Pinned cassette_records.
// [F] kShortMaxUs is POM2's midpoint, not the ROM's: READ's sync test
// (RD2 $FF0A, LDY #$24) takes a half under ~497 cycles (~0.487 ms) as the
// sync; here 375 µs also decides which halves count toward a header run
// (a 1 bit's ~490 µs halves do). Settled by: a header whose halves fall
// between 375 and 487 µs, read on a real machine.
constexpr double kShortMaxUs = (kZeroHalfUs + kOneHalfUs) / 2;     // 375: a 0 half or a sync half
constexpr double kBitPairMaxUs = 812.0 / 1.022727;                 // 794: a full 0 cycle below, a 1 above
constexpr double kHeaderMaxUs = 1000.0;                            // longer: a gap
constexpr int kMinHeaderRun = 64;     // ~42 ms of tone; the ROM writes seconds of it
// A pair of halves longer than a 1 bit's and shorter than a gap: header tone.
constexpr double kOnePairMaxUs = kOneHalfUs + kHeaderHalfUs;   // 1149
constexpr int kHeaderLookahead = 8;   // pairs looked at to tell the next header from a long 1

} // namespace

std::vector<TapeRecord> decodeRecords(const std::vector<uint32_t>& halfCycles, double hz)
{
    std::vector<TapeRecord> records;
    if (!(hz > 0)) return records;
    const double usPerCycle = 1e6 / hz;
    const std::size_t n = halfCycles.size();
    auto us = [&](std::size_t i) { return halfCycles[i] * usPerCycle; };
    auto pairUs = [&](std::size_t i) { return us(i) + us(i + 1); };
    std::size_t i = 0;
    while (i < n) {
        // A header: a run of halves neither short (a bit or the sync) nor a gap.
        int run = 0;
        while (i < n && run < kMinHeaderRun) {
            run = us(i) >= kShortMaxUs && us(i) < kHeaderMaxUs ? run + 1 : 0;
            ++i;
        }
        if (run < kMinHeaderRun) break;
        // [C] READ's RD2 loop: every half up to the first short one is the
        //     header; that short half and the next are the sync cycle.
        while (i < n && us(i) >= kShortMaxUs && us(i) < kHeaderMaxUs) ++i;
        if (i + 1 >= n || us(i) >= kShortMaxUs) continue;   // a gap: look for another header
        i += 2;
        // Bits, a pair of halves each, until a gap or the next header.
        std::vector<int> bits;
        while (i + 1 < n) {
            if (us(i) >= kHeaderMaxUs || us(i + 1) >= kHeaderMaxUs) break;
            const double pair = pairUs(i);
            if (pair >= kOnePairMaxUs) {
                int tone = 0, looked = 0;
                for (std::size_t j = i; j + 1 < n && looked < kHeaderLookahead; j += 2, ++looked)
                    if (pairUs(j) >= kOnePairMaxUs) ++tone;
                if (tone * 4 >= looked * 3) break;   // mostly tone: the next record's header
            }
            bits.push_back(pair > kBitPairMaxUs ? 1 : 0);
            i += 2;
        }
        const std::size_t count = bits.size() / 8;
        if (count < 2) continue;   // not even one byte and its checksum
        TapeRecord rec;
        // [C] II Plus WRITE ($FECD) emits 00 55 A3 followed by checksum 09.
        uint8_t sum = 0xFF;
        for (std::size_t k = 0; k < count; ++k) {
            uint8_t byte = 0;
            for (int b = 0; b < 8; ++b) byte = static_cast<uint8_t>((byte << 1) | bits[k * 8 + b]);
            if (k + 1 < count) {
                rec.bytes.push_back(byte);
                sum ^= byte;
            } else {
                // A truncated record can end with a data byte whose value
                // happens to match the XOR of its prefix.
                rec.checksumOk = bits.size() % 8 == 0 && byte == sum;
            }
        }
        records.push_back(std::move(rec));
    }
    return records;
}

TapeKind classify(const std::vector<TapeRecord>& records)
{
    if (records.empty()) return TapeKind::Empty;
    if (records.size() < 2 || !records.front().checksumOk) return TapeKind::Binary;
    const auto headerSize = records.front().bytes.size();
    if (headerSize != 2 && headerSize != 3) return TapeKind::Binary;
    const auto& header = records.front().bytes;
    const std::size_t declared = header[0] | (std::size_t{header[1]} << 8);
    const auto& body = records[1];
    // Tapes can declare a byte count or an end offset for an inclusive read.
    if (!body.checksumOk || body.bytes.size() < declared || body.bytes.size() - declared > 1)
        return TapeKind::UnverifiedBasic;
    return headerSize == 2 ? TapeKind::IntegerBasic : TapeKind::Applesoft;
}

std::vector<uint32_t> encodeRecords(const std::vector<std::vector<uint8_t>>& records, double hz, int headerHalfCycles)
{
    std::vector<uint32_t> out;
    auto half = [&](double us) { out.push_back(static_cast<uint32_t>(std::lround(us * hz / 1e6))); };
    for (const auto& rec : records) {
        for (int k = 0; k < headerHalfCycles; ++k) half(kHeaderHalfUs);
        half(kSyncFirstUs);
        half(kSyncSecondUs);
        uint8_t sum = 0xFF;
        // [C] II Plus monitor $FEED shifts the high bit into carry first,
        // passing eight successive bits to the pulse routine at $FCD6.
        auto byte = [&](uint8_t v) {
            for (int b = 7; b >= 0; --b) {
                const double us = (v >> b) & 1 ? kOneHalfUs : kZeroHalfUs;
                half(us);
                half(us);
            }
        };
        for (uint8_t v : rec) { byte(v); sum ^= v; }
        byte(sum);
        half(kOneHalfUs);              // the last edge
        half(400000.0);                // silence before the next record
    }
    return out;
}

} // namespace pom2::cassette
