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

// NoSlotClock — Dallas DS1216E SmartWatch smoke test.
//
// Drives `interceptRead` directly with the AppleWin-faithful protocol:
//   A2 = 0 read → "write" cycle, A0 carries the next magic-key bit
//   A2 = 1 read → "read" cycle, D0 carries the next clock-register bit
//
// Pins:
//   1. Pass-through is invisible when no host code touches the chip.
//   2. Walking the 64-bit magic key via A2=0 reads transitions to
//      clock-readout phase (pass-through D0 unaffected during the walk).
//   3. Reading from A2=1 addresses after a complete walk returns the
//      64 clock bits on D0, with D1..D7 untouched. The chip falls back
//      to pass-through after 64 readout bits.
//   4. A mismatched A0 bit during pattern matching makes the matcher
//      "sticky-dead" until an A2=1 read clears it (Dallas spec).
//   5. The packed BCD time round-trips through the readout to the
//      same fields the fake time source produced.
//   6. A stray A2=0 access DURING readout consumes exactly one clock bit
//      (AppleWin's ClockWrite advances the same ring position ClockRead
//      reads from), so an interleaved sequence still delivers the register
//      in order rather than stalling on one bit and losing the last.

#include "HostClock.h"
#include "NoSlotClock.h"

#include <cassert>
#include <cstdint>
#include <cstdio>
#include <string>
#include <cstdlib>
#include <ctime>
#include <vector>

namespace {

constexpr uint64_t kMagicKey = pom2::NoSlotClock::kMagicKey;

// Send one magic-key bit to the chip via an A2=0 read.
uint8_t feedKeyBit(pom2::NoSlotClock& nsc, uint8_t bit, uint8_t romFill = 0xEA)
{
    const uint16_t addr = static_cast<uint16_t>(
        0xF800 | (bit ? 0x01 : 0x00));   // A2=0, A0=bit
    return nsc.interceptRead(addr, romFill);
}

// Read one clock-register bit from the chip via an A2=1 read.
uint8_t readClockBit(pom2::NoSlotClock& nsc, uint8_t romFill = 0xEA)
{
    return nsc.interceptRead(0xF804, romFill);   // A2=1
}

// Walk the entire 64-bit magic key, asserting every read is pass-through
// (D0 of the ROM byte must remain unchanged during pattern matching).
void walkMagicKey(pom2::NoSlotClock& nsc, uint8_t romFill = 0xEA)
{
    for (int i = 0; i < 64; ++i) {
        const uint8_t bit = static_cast<uint8_t>((kMagicKey >> i) & 1);
        const uint8_t out = feedKeyBit(nsc, bit, romFill);
        if (out != romFill) {
            std::fprintf(stderr,
                "walkMagicKey: bit %d returned 0x%02X (want 0x%02X)\n",
                i, out, romFill);
            std::abort();
        }
    }
}

// Shift the 64-bit clock register out via 64 A2=1 reads. Reconstructs
// the register LSB-first into a u64.
uint64_t readClockRegister(pom2::NoSlotClock& nsc, uint8_t romFill = 0xEA)
{
    uint64_t out = 0;
    for (int i = 0; i < 64; ++i) {
        const uint8_t r = readClockBit(nsc, romFill);
        if ((r & 0xFE) != (romFill & 0xFE)) {
            std::fprintf(stderr,
                "readClockRegister: bit %d preserved-bits mismatch "
                "(got 0x%02X, want top 7 bits of 0x%02X)\n",
                i, r, romFill);
            std::abort();
        }
        out |= static_cast<uint64_t>(r & 1) << i;
    }
    return out;
}

// A host instant broken down without the host's zone (the clocks below are
// built zoneless, so the test does not depend on TZ).
std::tm* gmtimeOrLocal(const std::time_t* t, std::tm* out)
{
#if defined(_WIN32)
    gmtime_s(out, t);
#else
    gmtime_r(t, out);
#endif
    return out;
}

// ─── Test 1: pass-through is invisible ────────────────────────────────
void testPassThrough()
{
    pom2::NoSlotClock nsc;
    // 200 random reads — random mix of A2 values, both should leave
    // the ROM byte untouched in pass-through mode.
    for (int i = 0; i < 200; ++i) {
        const uint16_t addr = static_cast<uint16_t>(0xF800 + (i & 0x3F));
        const uint8_t r = nsc.interceptRead(addr, 0xA5);
        if (r != 0xA5) {
            std::fprintf(stderr,
                "passThrough: read %d (addr=0x%04X) = 0x%02X (want 0xA5)\n",
                i, addr, r);
            std::abort();
        }
    }
    std::printf("  ok: pass-through never modifies D0 outside readout\n");
}

// ─── Test 2: disabled chip is a literal pass-through ──────────────────
void testDisabled()
{
    pom2::NoSlotClock nsc;
    nsc.setEnabled(false);
    walkMagicKey(nsc, 0xBB);
    // Even a completed pattern walk on a disabled chip must not unlock
    // the clock — the next 64 A2=1 reads still return ROM verbatim.
    for (int i = 0; i < 64; ++i) {
        const uint8_t r = readClockBit(nsc, 0xBB);
        if (r != 0xBB) {
            std::fprintf(stderr,
                "disabled: read %d after key walk = 0x%02X (want 0xBB)\n",
                i, r);
            std::abort();
        }
    }
    std::printf("  ok: disabled chip ignores the magic key\n");
}

// ─── Test 3: full key walk → clock readout ────────────────────────────
// Fake time source: 2026-05-27 21:30:45, Wednesday (tm_wday=3 → dow=4).
std::tm fixedTime()
{
    std::tm tm{};
    tm.tm_sec  = 45;
    tm.tm_min  = 30;
    tm.tm_hour = 21;
    tm.tm_mday = 27;
    tm.tm_mon  = 4;     // May (0-based)
    tm.tm_year = 126;   // 2026 - 1900
    tm.tm_wday = 3;     // Wednesday (0=Sun) → dow=4 (1=Sun convention)
    return tm;
}

void testKeyWalkThenReadout()
{
    pom2::NoSlotClock nsc(&fixedTime);
    walkMagicKey(nsc);
    // Now in clock-readout phase. Pull 64 bits via A2=1 reads.
    const uint64_t reg = readClockRegister(nsc);

    auto bcd = [](int v) -> uint8_t {
        return static_cast<uint8_t>(((v / 10) << 4) | (v % 10));
    };

    const uint8_t hundredths = static_cast<uint8_t>((reg >>  0) & 0xFF);
    const uint8_t seconds    = static_cast<uint8_t>((reg >>  8) & 0xFF);
    const uint8_t minutes    = static_cast<uint8_t>((reg >> 16) & 0xFF);
    const uint8_t hours      = static_cast<uint8_t>((reg >> 24) & 0xFF);
    const uint8_t dow        = static_cast<uint8_t>((reg >> 32) & 0xFF);
    const uint8_t day        = static_cast<uint8_t>((reg >> 40) & 0xFF);
    const uint8_t month      = static_cast<uint8_t>((reg >> 48) & 0xFF);
    const uint8_t year       = static_cast<uint8_t>((reg >> 56) & 0xFF);

    auto check = [](const char* what, uint8_t got, uint8_t want) {
        if (got != want) {
            std::fprintf(stderr, "clock %s: got 0x%02X want 0x%02X\n",
                what, got, want);
            std::abort();
        }
    };
    check("0.01s", hundredths, 0x00);
    check("sec",   seconds,    bcd(45));
    pom2::NoSlotClock leap([] {
        auto time = fixedTime();
        time.tm_sec = 60;
        return time;
    });
    walkMagicKey(leap);
    check("leap second", static_cast<uint8_t>(readClockRegister(leap) >> 8), 0x59);
    check("min",   minutes,    bcd(30));
    check("hour",  hours,      bcd(21));
    check("dow",   dow,        bcd(4));   // tm_wday(3)+1 = 4
    check("day",   day,        bcd(27));
    check("month", month,      bcd(5));
    check("year",  year,       bcd(26));

    // After 64 readout bits the chip is back in pass-through; an
    // A2=1 read at this point returns the raw ROM byte.
    const uint8_t after = readClockBit(nsc, 0x99);
    if (after != 0x99) {
        std::fprintf(stderr, "post-readout: got 0x%02X want 0x99\n", after);
        std::abort();
    }
    std::printf("  ok: 64-bit RTC round-trips through D0 readout\n");
}

// ─── Test 4: mismatched bit wedges the matcher; A2=1 read clears ──────
void testStickyMismatch()
{
    pom2::NoSlotClock nsc(&fixedTime);
    // Walk 20 correct bits.
    for (int i = 0; i < 20; ++i) {
        const uint8_t b = static_cast<uint8_t>((kMagicKey >> i) & 1);
        feedKeyBit(nsc, b);
    }
    assert(nsc.keyBitsMatched() == 20);

    // Feed a wrong A0 — chip should sticky-disable writes.
    const uint8_t wrong = static_cast<uint8_t>(
        ((kMagicKey >> 20) & 1) ^ 1);
    feedKeyBit(nsc, wrong);

    // Subsequent A2=0 reads must be no-ops (write disabled). Walking
    // even a correct full sequence here does NOT unlock the clock.
    walkMagicKey(nsc);
    if (nsc.phase() == pom2::NoSlotClock::Phase::ReadingClock) {
        std::fprintf(stderr,
            "stickyMismatch: chip unlocked despite write-disabled state\n");
        std::abort();
    }

    // An A2=1 read clears the sticky disable. The next full walk
    // unlocks the clock as normal.
    (void)readClockBit(nsc);            // clears write-disable
    walkMagicKey(nsc);
    const uint64_t reg = readClockRegister(nsc);
    if ((reg & 0xFF) != 0x00 || ((reg >> 8) & 0xFF) != 0x45) {
        std::fprintf(stderr, "stickyMismatch: post-recovery readout "
                     "garbled (reg=0x%016llX)\n",
                     (unsigned long long)reg);
        std::abort();
    }
    std::printf("  ok: A2=1 read clears sticky-disable, recovery works\n");
}

// ─── Test 5: an A2=0 access during readout consumes a bit ─────────────
// AppleWin's ClockWrite, when the clock register is already enabled, is
//     else if (m_ClockRegister.NextBit()) m_bClockRegisterEnabled = false;
// and NextBit advances the SAME ring position ClockRead's ReadBit reads
// from — so a stray A2=0 access mid-readout consumes a bit, it does not
// merely count one. POM2 bumped its bit counter without shifting the
// register, which desynced the two: the next A2=1 read returned the bit the
// stray access had already burned, everything after came out one position
// late, and the 64th bit was lost when the counter ran out. Interleave one
// A2=0 access after every 8 bits and check the remaining bits are the
// clock's, still in order.
void testInterleavedWriteDuringReadout()
{
    pom2::NoSlotClock nsc(&fixedTime);
    walkMagicKey(nsc);

    auto bcd = [](int v) -> uint8_t {
        return static_cast<uint8_t>(((v / 10) << 4) | (v % 10));
    };
    // The register as the undisturbed readout would deliver it.
    const uint64_t want =
        (uint64_t)0x00           <<  0 |   // hundredths
        (uint64_t)bcd(45)        <<  8 |
        (uint64_t)bcd(30)        << 16 |
        (uint64_t)bcd(21)        << 24 |
        (uint64_t)bcd(4)         << 32 |
        (uint64_t)bcd(27)        << 40 |
        (uint64_t)bcd(5)         << 48 |
        (uint64_t)bcd(26)        << 56;

    int pos = 0;                       // ring position consumed so far
    while (pos < 64) {
        const uint8_t got = readClockBit(nsc);
        const uint8_t bit = static_cast<uint8_t>((want >> pos) & 1);
        if ((got & 1) != bit) {
            std::fprintf(stderr,
                "interleaved: bit %d = %u, want %u\n", pos, got & 1, bit);
            std::abort();
        }
        ++pos;
        // Every 8 bits, a stray A2=0 access: it must eat exactly one bit
        // of the register, so the NEXT A2=1 read continues at pos+1.
        if (pos % 8 == 0 && pos < 64) {
            (void)feedKeyBit(nsc, 0);
            ++pos;
        }
    }
    // 64 positions consumed → back to pass-through.
    if (nsc.phase() == pom2::NoSlotClock::Phase::ReadingClock) {
        std::fprintf(stderr, "interleaved: still in readout after 64 bits\n");
        std::abort();
    }
    const uint8_t after = readClockBit(nsc, 0x99);
    if (after != 0x99) {
        std::fprintf(stderr, "interleaved: post-readout got 0x%02X want 0x99\n",
                     after);
        std::abort();
    }
    std::printf("  ok: A2=0 access mid-readout consumes one clock bit\n");
}

// ─── Test 6: the snapshot cursors survive a round trip mid-readout ────
//
// `bitsMatched_` rests at exactly 64 for the WHOLE clock-readout phase — it
// is not zeroed when the key completes, it is what `phase()` and the matcher
// key off. The loader clamped it with `& 63`, which is the one legal value
// the mask cannot represent: 64 came back as 0, so a rewind taken while a
// ProDOS driver was shifting the date out restored a chip that had forgotten
// the key was ever matched. Clamping with `min` bounds the crafted values the
// mask was there to stop and keeps the legal one.
void testSnapshotMidReadoutRoundTrip()
{
    pom2::NoSlotClock a(&fixedTime);
    walkMagicKey(a);
    // Half a register shifted out: matcher parked at 64, cursor at 32.
    for (int i = 0; i < 32; ++i) (void)readClockBit(a);
    if (a.keyBitsMatched() != 64 || a.clockBitsRead() != 32) {
        std::fprintf(stderr, "setup: matched=%d read=%d, want 64/32\n",
                     a.keyBitsMatched(), a.clockBitsRead());
        std::abort();
    }

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);

    pom2::NoSlotClock b(&fixedTime);
    if (!b.loadSnapshotState(blob.data(), blob.size())) {
        std::fprintf(stderr, "loadSnapshotState rejected its own blob\n");
        std::abort();
    }
    if (b.keyBitsMatched() != 64 || b.clockBitsRead() != 32) {
        std::fprintf(stderr,
            "restored matched=%d read=%d, want 64/32 — the `& 63` clamp "
            "rewrote the legal resting value\n",
            b.keyBitsMatched(), b.clockBitsRead());
        std::abort();
    }
    // The remaining 32 bits must come out of the restored chip unchanged.
    for (int i = 32; i < 64; ++i) {
        if ((readClockBit(a, 0xEA) & 1) != (readClockBit(b, 0xEA) & 1)) {
            std::fprintf(stderr, "restored readout diverges at bit %d\n", i);
            std::abort();
        }
    }
    std::printf("  ok: mid-readout snapshot round-trips (matcher stays at 64)\n");
}

// ─── Test 7: crafted cursors are still bounded, and the reader is tolerant ──
void testSnapshotHostileAndTolerant()
{
    pom2::NoSlotClock a(&fixedTime);
    walkMagicKey(a);
    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);

    // Layout: magic[4] version[2] writeEnabled readingClock bitsMatched
    // bitsRead clockShift[8].
    {
        std::vector<uint8_t> bad = blob;
        bad[7] = 0;             // readingClock_ = false → matcher arm live
        bad[8] = 200;           // bitsMatched_
        bad[9] = 250;           // bitsRead_
        pom2::NoSlotClock c(&fixedTime);
        (void)c.loadSnapshotState(bad.data(), bad.size());
        // `kMagicKey >> bitsMatched_` is undefined at 64+, so the loader has
        // to bring an inconsistent pair back to a state the matcher can run.
        if (c.keyBitsMatched() >= 64) {
            std::fprintf(stderr, "hostile cursor left matcher at %d\n",
                         c.keyBitsMatched());
            std::abort();
        }
        for (int i = 0; i < 200; ++i) (void)c.interceptRead(0xF800 + (i & 7), 0xEA);
    }

    // A bumped version must not be rejected outright: the cards read
    // tolerantly and this section used to demand strict equality, which
    // makes the next bump orphan every .pom2snap the shipped build wrote.
    {
        std::vector<uint8_t> older = blob;
        older[4] = 1; older[5] = 0;    // version 1, the current floor
        pom2::NoSlotClock c(&fixedTime);
        if (!c.loadSnapshotState(older.data(), older.size())) {
            std::fprintf(stderr, "v1 blob rejected by the v1 reader\n");
            std::abort();
        }
    }
    {
        std::vector<uint8_t> future = blob;
        future[4] = 0xFF; future[5] = 0xFF;
        pom2::NoSlotClock c(&fixedTime);
        if (c.loadSnapshotState(future.data(), future.size())) {
            std::fprintf(stderr, "a version from the future was accepted\n");
            std::abort();
        }
    }
    {
        std::vector<uint8_t> zero = blob;
        zero[4] = 0; zero[5] = 0;
        pom2::NoSlotClock c(&fixedTime);
        if (c.loadSnapshotState(zero.data(), zero.size())) {
            std::fprintf(stderr, "version 0 was accepted\n");
            std::abort();
        }
    }
    std::printf("  ok: cursors clamped; version window is [1, current]\n");
}

}  // namespace

// Setting the clock (DS1216 data sheet): after the key, 64 A2=0 accesses
// write A0 into the register; the next readout returns what was written.
// AppleWin drops those bits, and POM2 did too — a SET-TIME utility's clock
// came straight back as host time.
std::tm fixedHostTime()
{
    std::tm t{};
    t.tm_year = 2026 - 1900; t.tm_mon = 9; t.tm_mday = 27;
    t.tm_hour = 12; t.tm_min = 0; t.tm_sec = 0; t.tm_isdst = -1;
    return t;
}

void testSetTime()
{
    pom2::NoSlotClock nsc(&fixedHostTime);
    walkMagicKey(nsc);
    auto bcd = [](int v) { return static_cast<uint64_t>(((v / 10) << 4) | (v % 10)); };
    const uint64_t reg = (bcd(5) << 8) | (bcd(4) << 16) | (bcd(3) << 24) | (bcd(6) << 32) |
                         (bcd(2) << 40) | (bcd(1) << 48) | (bcd(26) << 56);  // 2026-01-02 03:04:05
    for (int i = 0; i < 64; ++i)
        (void)nsc.interceptRead(static_cast<uint16_t>(0xF800 | ((reg >> i) & 1)), 0xEA);
    walkMagicKey(nsc);
    const uint64_t back = readClockRegister(nsc);
    auto field = [&](int n) { return static_cast<int>((back >> (8 * n)) & 0xFF); };
    if (field(1) != 0x05 || field(2) != 0x04 || field(3) != 0x03 ||
        field(5) != 0x02 || field(6) != 0x01 || field(7) != 0x26) {
        std::fprintf(stderr, "set time read back %016llx\n", static_cast<unsigned long long>(back));
        std::abort();
    }
    std::printf("  set-time round-trips through the chip: OK\n");
}

// ── The hours register carries the 12/24-hour MODE, not a reserved bit ──
//
// Dallas's own `DS1216E SmartWatch ROM 64/256K` data sheet — the one in the
// `1992 Dallas Semiconductor Product Data Book`, pp. 5-22..5-25 (bitsavers,
// components/dallasSemiconductor/_dataBooks; page images read):
//
//   p. 5-22: "The SmartWatch operates in either 24-hour or 12-hour format
//    with an AM/PM indicator."
//   p. 5-23, AM-PM/12/24 MODE: "Bit 7 of the hours register is defined as
//    the 12- or 24-hour mode select bit. When high, the 12-hour mode is
//    selected. In the 12-hour mode, bit 5 is the AM/PM bit with logic high
//    being PM. In the 24-hour mode, bit 5 is the second 10-hour bit
//    (20-23 hours)."
//   p. 5-24, Figure 2: register 3 = 12/24 | 0 | 10 A/P | HR | HOUR, range
//    01-12 or 00-23.
//
// The mode is STORED: a clock set in 12-hour form reads back in 12-hour
// form ([D] MAME ds1215.cpp:152-166 @ mame0289 keeps REG3_12 the same way).
// POM2 first masked the register with 0x3F (3 PM, 0xA3, came back as 23:00),
// then decoded the mode but always read back in 24-hour form (0xA3 → 0x15),
// which this test used to pin.
uint64_t setAndReadBack(pom2::NoSlotClock& nsc, uint8_t hoursReg, uint8_t dayReg)
{
    auto bcd = [](int v) { return static_cast<uint64_t>(((v / 10) << 4) | (v % 10)); };
    walkMagicKey(nsc);
    const uint64_t reg = (bcd(0) << 8) | (bcd(30) << 16) |
                         (static_cast<uint64_t>(hoursReg) << 24) |
                         (static_cast<uint64_t>(dayReg) << 32) |
                         (bcd(2) << 40) | (bcd(1) << 48) | (bcd(26) << 56);
    for (int i = 0; i < 64; ++i)
        (void)nsc.interceptRead(static_cast<uint16_t>(0xF800 | ((reg >> i) & 1)), 0xEA);
    walkMagicKey(nsc);
    return readClockRegister(nsc);
}

// Register 0: hundredths, 00-99 ([B] SMT manual pp. 28-29), of the source's own
// second; a written value counts on, through a saved record too.
int g_centi = 37, g_second = 0;
void testHundredths()
{
    auto source = [] { std::tm t = fixedHostTime(); t.tm_sec = g_second; return t; };
    pom2::NoSlotClock nsc(source, [] { return true; }, [] { return g_centi; });
    const auto low = [](pom2::NoSlotClock& c) { walkMagicKey(c); return static_cast<unsigned>(readClockRegister(c) & 0xFFFF); };
    const auto want = [](const char* what, unsigned got, unsigned expected) {
        if (got == expected) return;
        std::fprintf(stderr, "hundredths, %s: %04x, expected %04x\n", what, got, expected);
        std::abort();
    };
    want("host", low(nsc), 0x0037);
    walkMagicKey(nsc);   // set 05.00 at host 00.37
    const uint64_t reg = (0x05ull << 8) | (0x04ull << 16) | (0x03ull << 24) | (0x06ull << 32) |
                         (0x02ull << 40) | (0x01ull << 48) | (0x26ull << 56);
    for (int i = 0; i < 64; ++i)
        (void)nsc.interceptRead(static_cast<uint16_t>(0xF800 | ((reg >> i) & 1)), 0xEA);
    want("just set", low(nsc), 0x0500);
    g_centi = 62;
    want("a quarter later", low(nsc), 0x0525);
    std::vector<uint8_t> blob;
    nsc.appendSnapshotState(blob);
    pom2::NoSlotClock back(source, [] { return true; }, [] { return g_centi; });
    if (!back.loadSnapshotState(blob.data(), blob.size())) std::abort();
    g_second = 1; g_centi = 36;
    want("99, restored", low(back), 0x0599);
    g_centi = 37;
    want("the second turns", low(back), 0x0600);
    std::printf("  hundredths count and keep a written value: OK\n");
}

void testTwelveHourMode()
{
    struct Case { uint8_t reg; uint8_t want; const char* what; };
    const Case cases[] = {
        // 24-hour mode (bit 7 clear) reads back in 24-hour form.
        { 0x23, 0x23, "24-hour 23:00" },
        { 0x09, 0x09, "24-hour 09:00" },
        // 12-hour mode: bit 7 set, bit 5 = PM — and it stays set.
        { 0x83, 0x83, "12-hour 3 AM" },
        { 0xA3, 0xA3, "12-hour 3 PM" },
        // The two that make 12/24 wrap: 12 AM is midnight, 12 PM is noon.
        { 0x92, 0x92, "12-hour 12 AM (midnight)" },
        { 0xB2, 0xB2, "12-hour 12 PM (noon)" },
        { 0xB1, 0xB1, "12-hour 11 PM" },
    };
    for (const Case& c : cases) {
        pom2::NoSlotClock nsc(&fixedHostTime);
        const uint8_t got = static_cast<uint8_t>((setAndReadBack(nsc, c.reg, 0x06) >> 24) & 0xFF);
        if (got != c.want) {
            std::fprintf(stderr,
                "12/24 mode: %s wrote hours reg 0x%02X, read back 0x%02X "
                "(want 0x%02X)\n", c.what, c.reg, got, c.want);
            std::abort();
        }
    }
    // The mode survives the clock running on: 11 PM + 1 h is 12 AM.
    {
        std::time_t now = 1767398400;   // a normalised host instant
        auto host = [&]() { std::tm t{}; return *gmtimeOrLocal(&now, &t); };
        pom2::NoSlotClock nsc([&]() { return host(); }, [] { return true; });
        (void)setAndReadBack(nsc, 0xB1, 0x06);
        now += 3600;
        walkMagicKey(nsc);
        const uint8_t got = static_cast<uint8_t>((readClockRegister(nsc) >> 24) & 0xFF);
        if (got != 0x92) {
            std::fprintf(stderr, "12-hour mode lost after an hour: 0x%02X (want 0x92)\n", got);
            std::abort();
        }
    }
    std::printf("  hours register 12/24-hour mode bit kept: OK\n");
}

// DAY (register 4, 01-07) is a counter of its own ([B] p. 5-24, Figure 2):
// nothing ties it to the date. A guest that writes 3 for a date POM2 would
// call day 6 must read 3 back, and 4 the next day.
void testWrittenDayOfWeekKept()
{
    std::time_t now = 1767398400;
    auto host = [&]() { std::tm t{}; return *gmtimeOrLocal(&now, &t); };
    pom2::NoSlotClock nsc([&]() { return host(); }, [] { return true; });
    const uint64_t back = setAndReadBack(nsc, 0x09, 0x03);
    if (((back >> 32) & 0xFF) != 0x03) {
        std::fprintf(stderr, "written day 3 read back as %02llx\n",
                     static_cast<unsigned long long>((back >> 32) & 0xFF));
        std::abort();
    }
    now += 24 * 3600;
    walkMagicKey(nsc);
    const uint64_t next = readClockRegister(nsc);
    if (((next >> 32) & 0xFF) != 0x04) {
        std::fprintf(stderr, "day after written day 3 read %02llx (want 04)\n",
                     static_cast<unsigned long long>((next >> 32) & 0xFF));
        std::abort();
    }
    // Both travel in the snapshot (v3); a v2 record predates them and comes
    // back 24-hour with the day derived from the date.
    (void)setAndReadBack(nsc, 0xA3, 0x03);
    std::vector<uint8_t> blob;
    nsc.appendSnapshotState(blob);
    pom2::NoSlotClock b([&]() { return host(); }, [] { return true; });
    if (!b.loadSnapshotState(blob.data(), blob.size())) std::abort();
    walkMagicKey(b);
    const uint64_t restored = readClockRegister(b);
    if (((restored >> 24) & 0xFF) != 0xA3 || ((restored >> 32) & 0xFF) != 0x03) {
        std::fprintf(stderr, "v3 snapshot lost mode/day: %016llx\n",
                     static_cast<unsigned long long>(restored));
        std::abort();
    }
    std::vector<uint8_t> v2(blob.begin(), blob.end() - 2);
    v2[4] = 2; v2[5] = 0;
    pom2::NoSlotClock c([&]() { return host(); }, [] { return true; });
    if (!c.loadSnapshotState(v2.data(), v2.size())) {
        std::fprintf(stderr, "a v2 record was refused\n");
        std::abort();
    }
    walkMagicKey(c);
    if (((readClockRegister(c) >> 24) & 0x80) != 0) {
        std::fprintf(stderr, "a v2 record came back in 12-hour mode\n");
        std::abort();
    }
    std::printf("  written day of week and 12-hour mode kept, v2 records load: OK\n");
}

#ifndef _WIN32
// ── A set clock through the repeated autumn hour (bug hunt 2026-11-17) ───
// The guest's offset was applied with tm_isdst forced to -1, so mktime read
// both 02:30s of 2026-10-25 (CEST, then CET, an hour apart) as the same
// instant: a clock set one day ahead read 02:30 twice, then jumped. The
// chip counts elapsed time ([B] DS1216E). A POSIX TZ string: no tzdata.
std::time_t g_dstNow = 0;
std::tm dstHostTime()
{
    std::tm out{};
    localtime_r(&g_dstNow, &out);
    return out;
}

void testRepeatedAutumnHour()
{
    const char* oldTz = std::getenv("TZ");
    const std::string saved = oldTz ? oldTz : "";
    ::setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    ::tzset();
    g_dstNow = 1792888200;                       // 2026-10-25 00:30 UTC = 02:30 CEST
    pom2::NoSlotClock nsc(&dstHostTime);
    walkMagicKey(nsc);
    auto bcd = [](int v) { return static_cast<uint64_t>(((v / 10) << 4) | (v % 10)); };
    const uint64_t reg = (bcd(0) << 8) | (bcd(30) << 16) | (bcd(2) << 24) | (bcd(2) << 32) |
                         (bcd(26) << 40) | (bcd(10) << 48) | (bcd(26) << 56);  // 2026-10-26 02:30
    for (int i = 0; i < 64; ++i)
        (void)nsc.interceptRead(static_cast<uint16_t>(0xF800 | ((reg >> i) & 1)), 0xEA);
    walkMagicKey(nsc);
    const uint8_t first = static_cast<uint8_t>((readClockRegister(nsc) >> 24) & 0xFF);
    g_dstNow += 3600;                            // 02:30 again, now CET
    walkMagicKey(nsc);
    const uint8_t second = static_cast<uint8_t>((readClockRegister(nsc) >> 24) & 0xFF);
    if (oldTz) ::setenv("TZ", saved.c_str(), 1); else ::unsetenv("TZ");
    ::tzset();
    if (first != 0x02 || second != 0x03) {
        std::fprintf(stderr, "repeated autumn hour: hours read $%02X then $%02X, want $02 then $03\n",
                     first, second);
        std::abort();
    }
    std::printf("  a set clock counts through the repeated autumn hour: OK\n");
}

// The chip's counters are in no zone: a time set inside the hour the host skips
// in spring reads back as it was set (bug hunt 2026-12-30: 02:30 read 03:30).
void testSetInTheSkippedHour()
{
    const char* oldTz = std::getenv("TZ");
    const std::string saved = oldTz ? oldTz : "";
    ::setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    ::tzset();
    g_dstNow = 1792888200;
    pom2::NoSlotClock nsc(&dstHostTime);
    walkMagicKey(nsc);
    auto bcd = [](int v) { return static_cast<uint64_t>(((v / 10) << 4) | (v % 10)); };
    const uint64_t reg = (bcd(30) << 16) | (bcd(2) << 24) | (bcd(1) << 32) |
                         (bcd(29) << 40) | (bcd(3) << 48) | (bcd(26) << 56);  // 2026-03-29 02:30
    for (int i = 0; i < 64; ++i)
        (void)nsc.interceptRead(static_cast<uint16_t>(0xF800 | ((reg >> i) & 1)), 0xEA);
    std::vector<uint8_t> blob;
    nsc.appendSnapshotState(blob);
    pom2::NoSlotClock other(&dstHostTime);
    const bool loaded = other.loadSnapshotState(blob.data(), blob.size(), true);
    walkMagicKey(nsc);
    const unsigned a = (readClockRegister(nsc) >> 16) & 0xFFFF;
    walkMagicKey(other);
    const unsigned b = (readClockRegister(other) >> 16) & 0xFFFF;
    if (oldTz) ::setenv("TZ", saved.c_str(), 1); else ::unsetenv("TZ");
    ::tzset();
    if (!loaded || a != 0x0230 || b != 0x0230) {
        std::fprintf(stderr, "set to 02:30, an hour the clock jumps over: reads %04X, %04X restored\n", a, b);
        std::abort();
    }
    std::printf("  a time set in the hour the host's clock jumps over is kept: OK\n");
}

// An input recording's clock gives local fields as UTC: starting or stopping one
// must not move a set clock by the host's zone (bug hunt 2026-12-30: 10:00 read 14:00).
void testSetAcrossARecording()
{
    const char* oldTz = std::getenv("TZ");
    const std::string saved = oldTz ? oldTz : "";
    ::setenv("TZ", "<+04>-4", 1);
    ::tzset();
    g_dstNow = 1792888200;
    static int context = 0;
    const auto recording = [](bool on) {
        if (on) pom2::setHostTimeOverride([](void*) { return pom2::utcTime(g_dstNow + 14400); }, &context, nullptr, 14400);
        else    pom2::setHostTimeOverride(nullptr, nullptr);
    };
    auto bcd = [](int v) { return static_cast<uint64_t>(((v / 10) << 4) | (v % 10)); };
    const uint64_t reg = (bcd(10) << 24) | (bcd(4) << 32) | (bcd(30) << 40) | (bcd(12) << 48) | (bcd(26) << 56);
    unsigned hour[4] = {};
    for (int first = 0; first < 2; ++first) {          // set before, then during, a recording
        const auto source = []() { return pom2::hostTimeOverridden() ? pom2::hostLocalTimeNow() : dstHostTime(); };
        pom2::NoSlotClock nsc(source);
        recording(first != 0);
        walkMagicKey(nsc);
        for (int i = 0; i < 64; ++i)
            (void)nsc.interceptRead(static_cast<uint16_t>(0xF800 | ((reg >> i) & 1)), 0xEA);
        for (int k = 0; k < 2; ++k) {
            if (k) recording(first == 0);
            walkMagicKey(nsc);
            hour[first * 2 + k] = (readClockRegister(nsc) >> 24) & 0xFF;
        }
        recording(false);
    }
    if (oldTz) ::setenv("TZ", saved.c_str(), 1); else ::unsetenv("TZ");
    ::tzset();
    for (const unsigned h : hour)
        if (h != 0x10) {
            std::fprintf(stderr, "set to 10:00 across a recording: %02X %02X %02X %02X\n", hour[0], hour[1], hour[2], hour[3]);
            std::abort();
        }
    std::printf("  a set clock does not move when a recording starts or stops: OK\n");
}
#endif

int main()
{
    std::printf("NoSlotClock smoke test\n");
#ifndef _WIN32
    testRepeatedAutumnHour();
    testSetInTheSkippedHour();
    testSetAcrossARecording();
#endif
    testSetTime();
    testHundredths();
    testTwelveHourMode();
    testWrittenDayOfWeekKept();
    testPassThrough();
    testDisabled();
    testKeyWalkThenReadout();
    testStickyMismatch();
    testInterleavedWriteDuringReadout();
    testSnapshotMidReadoutRoundTrip();
    testSnapshotHostileAndTolerant();
    std::printf("PASS\n");
    return 0;
}
