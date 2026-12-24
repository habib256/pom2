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

// What "DRIVES OFF" does to the Disk II controller (VALIDATION-008).
//
// [B] Apple drawing 050-0005-01 rev 01 (4/78) and Sather, Understanding the
//     Apple II, Fig. 9.8 (p. 9-12) and p. 9-13, read on page images: the
//     556's MOTOR ON output is the common clear (pin 1) of the 74LS174 A3 —
//     the sequencer's four state flip-flops and the two read-pulse
//     synchronisers — and gates the clock of it and of the 74LS323 data
//     register. RES clears the 74LS259 (the switches) and the 556. The phase
//     latches are not on the MOTOR ON net.
// [A] AppleWin issue #926 (2024-09-22/28, logic analyser on a real card):
//     $C0E8 leaves PH0 alone.
// Full citation: DiskIICard_Sequencer.cpp, clearSequencerFlipFlops.
//
//  A. Both sequencers (Apple's P6, POM2's own): once the 556 times out the
//     sequencer is at state 0 (MAME's lss_start keeps the state bits) and
//     the data register holds its byte through the whole OFF period; at
//     enable the sequencer starts from state 0. The register is still
//     zeroed at enable, as MAME does — a known divergence from the card,
//     kept for the owner's decision (DiskIICard.cpp, lssStart): this test
//     pins it so the change, when it comes, is deliberate. Reading resumes.
//  B. The phase latches survive DRIVES OFF: phase 1 left on, drive off and
//     timed out, drive on, phase 2 on — the head sees 1+2 (a half step),
//     not 2 alone (AppleWin clears the magnets on $C0E8).
//  C. RESET turns the drive off at once and clears the sequencer (the
//     register: zeroed, the same known divergence).
//  D. An IWM host (the //c) clears the state like the Disk II.

#include "TestTempPath.h"
#include "DiskIICard.h"
#include "DiskImage.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++failures;
}

void put32(std::vector<uint8_t>& v, size_t o, uint32_t x)
{
    for (int i = 0; i < 4; ++i) v[o + size_t(i)] = uint8_t(x >> (8 * i));
}
void put16(std::vector<uint8_t>& v, size_t o, uint16_t x)
{
    v[o] = uint8_t(x); v[o + 1] = uint8_t(x >> 8);
}

// A WOZ1 with one track (quarter-tracks 0 and 1) of 6400 $AA nibbles: from
// any 1, the next eight cells read 10101010, so every framed byte is $AA.
fs::path writeWoz(const std::string& name)
{
    std::vector<uint8_t> f(12, 0);
    std::memcpy(f.data(), "WOZ1", 4);
    f[4] = 0xFF; f[5] = 0x0A; f[6] = 0x0D; f[7] = 0x0A;
    std::vector<uint8_t> info(8 + 60, 0);
    std::memcpy(info.data(), "INFO", 4); put32(info, 4, 60);
    info[8] = 1; info[9] = 1; info[8 + 39] = 32;
    f.insert(f.end(), info.begin(), info.end());
    std::vector<uint8_t> tmap(8 + 160, 0xFF);
    std::memcpy(tmap.data(), "TMAP", 4); put32(tmap, 4, 160);
    tmap[8] = 0; tmap[9] = 0;
    f.insert(f.end(), tmap.begin(), tmap.end());
    std::vector<uint8_t> trks(8 + 6656, 0);
    std::memcpy(trks.data(), "TRKS", 4); put32(trks, 4, 6656);
    for (int i = 0; i < 6400; ++i) trks[8 + size_t(i)] = 0xAA;
    put16(trks, 8 + 6646, 6400);
    put16(trks, 8 + 6648, 6400 * 8);
    put16(trks, 8 + 6650, 0xFFFF);
    f.insert(f.end(), trks.begin(), trks.end());
    const fs::path p = pom2test::tempDir() / name;
    std::ofstream o(p, std::ios::binary | std::ios::trunc);
    o.write(reinterpret_cast<const char*>(f.data()), std::streamsize(f.size()));
    return p;
}

std::string p6Path()
{
    for (const char* root : { "", "../", "../../" }) {
        const std::string p = std::string(root) + "roms/diskii_p6.rom";
        std::error_code ec;
        if (fs::exists(p, ec)) return p;
    }
    return {};
}

constexpr uint64_t kSecond = 1022727;

struct Rig {
    DiskIICard card{6};
    fs::path path;
    Rig(const std::string& tag, const std::string& p6 = {}, bool iwm = false)
    {
        card.setIwmHost(iwm);
        if (!p6.empty()) card.loadLssRom(p6);
        path = writeWoz("pom2_drives_off_" + tag + ".woz");
        card.setWriteBackEnabled(false);   // reads only: nothing to commit
        if (!card.insertDisk(0, path.string())) std::printf("  insert failed: %s\n", tag.c_str());
    }
    ~Rig()
    {
        std::error_code ec;
        fs::remove(path, ec);
    }
    uint8_t rd(int r) { return card.deviceSelectRead(uint8_t(r)); }
    void run(uint64_t cycles)
    {
        while (cycles) {
            const int n = int(cycles < 64 ? cycles : 64);
            card.advanceCycles(n);
            cycles -= uint64_t(n);
        }
    }
    void spinUp() { rd(0x9); rd(0xA); rd(0xE); rd(0xC); run(20000); }
    // The next byte the sequencer frames (bit 7 set), as RWTS polls for it.
    uint8_t nextByte()
    {
        for (int i = 0; i < 400; ++i) {
            const uint8_t b = rd(0xC);
            if (b & 0x80) return b;
            run(3);
        }
        return 0;
    }
};

void testDrivesOff(const std::string& p6)
{
    const bool own = p6.empty();
    std::printf("A. the drive off, timed out, then on (%s)\n",
                own ? "POM2's own sequencer" : "Apple's P6");
    Rig r(own ? "own" : "p6", p6);
    r.spinUp();
    check(r.nextByte() == 0xAA, "reading: $AA");
    bool running = false;
    for (int i = 0; i < 64 && !running; ++i) { r.run(1); running = !r.card.sequencerCleared(); }
    check(running, "a running sequencer is away from state 0");

    r.rd(0x8);                          // DRIVES OFF: the 556 starts
    r.run(kSecond / 2);
    check(r.card.isMotorOn(), "half a second later: the 556 still holds MOTOR ON");
    r.run(kSecond);
    check(!r.card.isMotorOn(), "1.5 s later: the 556 has timed out");
    check(r.card.sequencerCleared(), "MOTOR ON low: state 0, no pulse, WR DATA low");
    const uint8_t held = r.card.dataRegister();
    std::printf("  held $%02X\n", held);
    r.run(2 * kSecond);
    check(r.card.dataRegister() == held, "two seconds off: the register still holds");
    check(r.rd(0xC) == held, "an even read shows the held byte");
    check(r.card.sequencerCleared(), "reading while off runs nothing");

    r.rd(0x9);                          // drive on: MOTOR ON high
    check(r.card.sequencerCleared(), "at enable: the sequencer starts from state 0");
    check(r.card.dataRegister() == 0x00,
          "at enable: zeroed (MAME's lss_start; the card would hold it)");
    r.run(20000);
    check(r.nextByte() == 0xAA, "reading resumes: $AA");
}

// [A] AppleWin #1433, issuecomment-3367337556: A2M00003, door open.
// Reproduce both polarities of the held byte with and without a P6 ROM.
void testSenseOff(const std::string& p6, bool woz)
{
    std::printf("WPT across motor timeout (%s)\n", woz ? "WOZ" : p6.empty() ? "byte" : "P6");
    DiskIICard card(6);
    card.setIwmHost(false);
    if (!p6.empty()) check(card.loadLssRom(p6), "load P6");
    const auto path = woz ? writeWoz("pom2_drives_wpt.woz")
                          : pom2test::tempDir() / "pom2_drives_wpt.nib";
    if (!woz) {
        const std::string data(35 * 6656, char(0xAA));
        std::ofstream(path, std::ios::binary).write(data.data(), data.size());
    }
    auto sense = [&] {
        card.deviceSelectRead(0xD);
        card.advanceCycles(4); // LDA $C0ED / LDA $C0EE
        return card.deviceSelectRead(0xE);
    };
    auto stop = [&] {
        card.deviceSelectRead(8);
        card.advanceCycles(1200000);
        check(!card.isMotorOn(), "556 timed out");
    };
    card.setWriteBackEnabled(true);
    check(card.insertDisk(path.string()), "mount WPT medium");
    check(card.usingBitLss() == (woz || !p6.empty()), "expected data path");
    card.deviceSelectRead(9);
    card.setDriveHostWriteProtected(0, false);
    card.advanceCycles(64);
    if (p6.empty() && !woz) {
        stop();
        check(sense() == 0xAA, "WPT cannot replace a stopped data byte");
        check(card.deviceSelectRead(0xC) == 0xAA, "same byte at Q6 low");
        card.deviceSelectRead(9);
    }
    check(sense() == 0, "WPT writable reads $00");
    stop();
    card.setDriveHostWriteProtected(0, true);
    check(sense() == 0, "WPT change while stopped still reads $00");
    card.deviceSelectRead(9);
    card.advanceCycles(64);
    check(sense() == 0xFF, "WPT protected reads $FF after enable");
    card.deviceSelectRead(8);
    card.advanceCycles(64);
    card.setDriveHostWriteProtected(0, false);
    check(sense() == 0, "WPT follows the notch during coast");
    card.setDriveHostWriteProtected(0, true);
    check(sense() == 0xFF, "WPT returns to $FF during coast");
    stop();
    check(card.ejectDisk(), "eject stopped disk");
    check(sense() == 0xFF, "WPT holds $FF across eject");
    for (uint8_t off = 0; off < 16; off += 2)
        check(card.deviceSelectRead(off) == 0xFF, "even read holds $FF after eject");
    card.deviceSelectRead(9);
    card.advanceCycles(64);
    check(sense() == 0, "WPT empty reads $00 after enable");
    std::error_code ec;
    fs::remove(path, ec);
}

void testPhasesSurvive()
{
    std::printf("B. DRIVES OFF leaves the phase latches\n");
    Rig r("phases");
    r.rd(0x9); r.rd(0xA); r.run(1000);
    r.rd(0x3);                          // phase 1 on: quarter-track 2
    r.run(30000);
    check(r.card.getQuarterTrack(0) == 2, "phase 1: quarter-track 2");
    r.rd(0x8);
    r.run(2 * kSecond);                 // off and timed out, phase 1 latched
    check(!r.card.isMotorOn(), "the drive is off");
    r.rd(0x9);
    r.rd(0x5);                          // phase 2 on, phase 1 still on
    r.run(30000);
    std::printf("  quarter-track %d\n", r.card.getQuarterTrack(0));
    check(r.card.getQuarterTrack(0) == 3,
          "phases 1+2: quarter-track 3 (phase 2 alone would pull to 4)");
}

void testReset(const std::string& p6)
{
    std::printf("C. RESET clears the sequencer (%s)\n",
                p6.empty() ? "POM2's own sequencer" : "Apple's P6");
    Rig r(p6.empty() ? "resetown" : "resetp6", p6);
    r.spinUp();
    const uint8_t b = r.nextByte();
    const uint8_t held = r.card.dataRegister();
    check(b == 0xAA && held == 0xAA, "a byte in the register");
    r.card.onReset();
    check(!r.card.isMotorOn(), "RESET: the drive off at once");
    check(r.card.sequencerCleared(), "RESET: state 0");
    check(r.card.dataRegister() == 0x00,
          "RESET: register zeroed (MAME; the card would hold it)");
    r.card.onPowerCycle();
    check(r.card.sequencerCleared(), "power cycle: state 0");
}

void testIwmHost(const std::string& p6)
{
    std::printf("D. an IWM host clears the sequencer too\n");
    Rig r("iwm", p6, /*iwm=*/true);
    r.spinUp();
    check(r.nextByte() == 0xAA, "reading: $AA");
    r.rd(0x8);
    r.run(2 * kSecond);
    check(!r.card.isMotorOn(), "the drive is off");
    check(r.card.sequencerCleared(), "state 0, as on the Disk II");
    r.rd(0x9);
    check(r.card.sequencerCleared(), "at enable: state 0");
}

} // namespace

int main()
{
    const std::string p6 = p6Path();
    testSenseOff({}, false);
    testSenseOff({}, true);
    if (!p6.empty()) testSenseOff(p6, false);
    testDrivesOff({});
    if (!p6.empty()) testDrivesOff(p6);
    else std::printf("A (P6): roms/diskii_p6.rom absent, skipped\n");
    testPhasesSurvive();
    testReset({});
    if (!p6.empty()) testReset(p6);
    testIwmHost(p6);
    if (failures) {
        std::printf("diskii_drives_off: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("diskii_drives_off: OK\n");
    return 0;
}
