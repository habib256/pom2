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

// zip_chip — the Zip Chip in the 6502 socket (ZipChip.h), per MAME
// src/mame/apple/apple2e.cpp. Driven through a real EmulationController on
// a //e, because the hooks live in Memory's $C0xx path and the speed lives
// in the controller's per-chunk budget:
//
//   * locked: $C05A/$C05B/$C05C writes do nothing to the chip, reads of
//     $C058-$C05F are plain annunciators — and AN0 still follows them;
//   * unlock = four $5A writes to $C05A in a row; an intervening I/O write
//     cancels it; $A5 locks;
//   * unlocked: the register reads ($C058 = $C0, $C05C = mask, $C05E state),
//     $C05A = stop, $C05B = go — visible in Memory::cpuSpeedMultiplier AND in
//     the cycles a frame actually burns;
//   * unlocked + fast, a READ of $C058 skips the annunciator; a WRITE only
//     never does, and the registers $C05A-$C05F, read or written, only once
//     their instruction has run from the cache (cachedWrites);
//   * slot 6 ($C0E0) opens the 52 ms slow-down window under the reset mask;
//   * a ][+ (no iieMode) decodes it too, and it is the 65C02 there: the
//     registers, the 4 MHz frame, $C05E with the //e switches at 0, the
//     language card, the slot-6 window, both resets; on a ][+ and an
//     unenhanced //e the CPU dispatches 65C02 while the chip is in, apart
//     from the TransWarp's own substitute; reset re-locks it;
//   * $C05D, the speed: all 256 bytes against Table 3 of the manual, $80-$83
//     (no row: POM2's 1.0000 MHz), the speed in the frame a tick burns, the
//     slice end at the write, the windows at stock under 2 and 0.6667 MHz,
//     a locked write ignored, reset back to $00, the snapshot blob v1 + v2.

#include "CpuClock.h"
#include "EmulationController.h"
#include "M6502.h"
#include "Memory.h"
#include <string_view>
#include <memory>
#include "SlotPeripheral.h"
#include "TranswarpCard.h"
#include "ZipChip.h"

#include <cmath>
#include <cstdio>
#include <iterator>
#include <vector>

namespace {
int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}

void unlock(Memory& m) { for (int i = 0; i < 4; ++i) m.memWrite(0xC05A, 0x5A); }

long burnFrame(EmulationController& c)
{
    uint64_t before;
    { auto st = c.lockState(); before = st.memory().getCycleCounter(); }
    c.tickFrame();
    auto st = c.lockState();
    return static_cast<long>(st.memory().getCycleCounter() - before);
}

constexpr double kStockHz = 1022727.0;
bool nearCount(uint64_t got, double want) { return std::fabs(double(got) - want) <= 1.0; }

// ── $C05D: Table 3, ZIP CHIP Instruction Manual p. 23, typed from the
// page image (ZipChip.h § Speed register). Every byte of the 256 falls in
// exactly one pattern, so every row is tried with all its X combinations.
struct SpeedRow { const char* bits; double mhz; };
constexpr SpeedRow kTable3[] = {
    {"000000XX", 4.0000}, {"000001XX", 2.6667}, {"00001XXX", 3.0000},
    {"0001XXXX", 3.2000}, {"001XXXXX", 3.3333}, {"010000XX", 2.0000},
    {"010001XX", 1.3333}, {"01001XXX", 1.5000}, {"0101XXXX", 1.6000},
    {"011XXXXX", 1.6667}, {"100001XX", 0.6667}, {"10001XXX", 0.7500},
    {"1001XXXX", 0.8000}, {"101XXXXX", 0.8333}, {"110000XX", 1.3333},
    {"110001XX", 0.8889}, {"11001XXX", 1.0000}, {"1101XXXX", 1.0667},
    {"111XXXXX", 1.1111},
};
// Not in Table 3: Table 2's bits read as Clk/4. POM2's choice, [F].
constexpr SpeedRow kNoRow = {"100000XX", 1.0000};

bool matches(const char* bits, unsigned v)
{
    for (int i = 0; i < 8; ++i) {
        const unsigned bit = (v >> (7 - i)) & 1u;
        if (bits[i] != 'X' && static_cast<unsigned>(bits[i] - '0') != bit) return false;
    }
    return true;
}

void speedTable()
{
    int distinctRowsSeen[20] = {};
    for (unsigned v = 0; v < 256; ++v) {
        const SpeedRow* row = nullptr;
        int hits = 0;
        for (std::size_t i = 0; i < std::size(kTable3); ++i)
            if (matches(kTable3[i].bits, v)) { row = &kTable3[i]; ++hits; ++distinctRowsSeen[i]; }
        if (matches(kNoRow.bits, v)) { row = &kNoRow; ++hits; ++distinctRowsSeen[19]; }
        if (hits != 1) { std::printf("FAIL: $%02X matches %d patterns\n", v, hits); ++failures; continue; }
        const double mhz = pom2::ZipChip::speedHzFor(static_cast<uint8_t>(v)) / 1e6;
        if (std::fabs(mhz - row->mhz) > 0.00005 + 1e-12) {
            std::printf("FAIL: $%02X (%s) runs at %.6f MHz, Table 3 prints %.4f\n",
                        v, row->bits, mhz, row->mhz);
            ++failures;
        }
    }
    for (int n : distinctRowsSeen) expect(n >= 4, "every pattern is tried with all its X values");
    // The prose: twenty patterns (p. 14, p. 22), eighteen distinct speeds (p. 23).
    std::vector<double> speeds;
    for (unsigned v = 0; v < 256; ++v) {
        const double s = pom2::ZipChip::speedHzFor(static_cast<uint8_t>(v));
        bool seen = false;
        for (double t : speeds) if (std::fabs(t - s) < 1e-3) seen = true;
        if (!seen) speeds.push_back(s);
    }
    expect(speeds.size() == 18, "the twenty patterns give eighteen distinct speeds");
}

// The register on the live machine: unlocked writes, the frame a speed
// burns, the slice end at the write, the slow-down windows under a speed
// other than 4 MHz (above and below stock), the lock, and back to $00.
void speedRegisterLive(EmulationController& c, pom2::ZipChip& zip)
{
    const long cpf = POM2_TIMING_NTSC.cyclesPerFrame;
    {
        auto st = c.lockState();
        Memory& m = st.memory();
        expect(zip.unlocked() && zip.fast() && zip.speedRegister() == 0x00,
               "speed: unlocked, fast, $C05D = $00 since reset");
        (void)m.takeSliceEndRequest();
        m.memWrite(0xC05D, 0x40);
        expect(zip.speedRegister() == 0x40, "$C05D takes $40 unlocked");
        expect(std::fabs(m.cpuSpeedMultiplier() - 2000000.0 / kStockHz) < 1e-9, "$40 = 2.0000 MHz");
        expect(m.takeSliceEndRequest(), "a change of speed ends the CPU slice at the write");
        m.memWrite(0xC05D, 0x43);                       // bits 1-0 unused
        expect(!m.takeSliceEndRequest(), "the same speed written again ends nothing");
        expect(m.memRead(0xC05D) == 0x00, "a read of $C05D unlocked is $00");
    }
    const long twoMHz = burnFrame(c);
    expect(std::fabs(double(twoMHz) / double(cpf) - 2000000.0 / kStockHz) < 0.02, "$40: a 2 MHz frame");
    expect(std::fabs(c.emulatedCpuClockHz() - 2000000.0) < 2.0, "devices told 2 MHz");
    {
        auto st = c.lockState();
        Memory& m = st.memory();
        // A slot window under 2 MHz: the stock clock, then 2 MHz again.
        (void)m.memRead(0xC0E0);
        uint64_t t0 = m.getCycleCounter();
        uint64_t slowLen = zip.speedChangeAt(t0) - t0;
        expect(slowLen > 0.051 * kStockHz && slowLen < 0.053 * kStockHz, "a 52 ms window");
        expect(m.cpuSpeedMultiplier() == 1.0, "2 MHz: the slot-6 window runs at stock");
        expect(nearCount(zip.stockCyclesBetween(t0, t0 + slowLen + 2000),
                         double(slowLen) + 2000.0 * kStockHz / 2000000.0),
               "2 MHz: stock time = the window 1:1, then 2000 CPU cycles at 2 MHz");
        m.advanceCycles(static_cast<int>(slowLen) + 1);
        expect(std::fabs(m.cpuSpeedMultiplier() - 2000000.0 / kStockHz) < 1e-9,
               "the window over, back to 2 MHz");

        // Below stock: $84 = 0.6667 MHz, a multiplier under 1.
        m.memWrite(0xC05D, 0x84);
        const double slowMul = (4000000.0 / 4.0 * 2.0 / 3.0) / kStockHz;
        expect(slowMul < 1.0 && std::fabs(m.cpuSpeedMultiplier() - slowMul) < 1e-9,
               "$84 = 0.6667 MHz, under the stock clock");
        // Its window runs at the STOCK clock: faster than the set speed.
        (void)m.memRead(0xC0E0);
        t0 = m.getCycleCounter();
        slowLen = zip.speedChangeAt(t0) - t0;
        expect(m.cpuSpeedMultiplier() == 1.0, "0.6667 MHz: a slot window runs at stock");
        expect(nearCount(zip.stockCyclesBetween(t0, t0 + slowLen + 1000),
                         double(slowLen) + 1000.0 * kStockHz / (2000000.0 / 3.0)),
               "0.6667 MHz: 1000 CPU cycles past the window are ~1534 stock cycles");
        m.advanceCycles(static_cast<int>(0.051 * kStockHz));
        expect(m.cpuSpeedMultiplier() == 1.0, "51 ms in: still the window");
        m.advanceCycles(static_cast<int>(0.002 * kStockHz));
        expect(std::fabs(m.cpuSpeedMultiplier() - slowMul) < 1e-9, "53 ms: back to 0.6667 MHz");
        // The 5 ms speaker window as well (mask bit 0; $E4 at reset has it off).
        m.memWrite(0xC05C, static_cast<uint8_t>(pom2::ZipChip::kResetSlotSpk | 0x01));
        m.memWrite(0xC030, 0x00);
        expect(m.cpuSpeedMultiplier() == 1.0, "0.6667 MHz: a speaker click runs at stock");
        m.advanceCycles(static_cast<int>(0.0051 * kStockHz));
        expect(std::fabs(m.cpuSpeedMultiplier() - slowMul) < 1e-9, "5 ms later: 0.6667 MHz");
        m.memWrite(0xC05C, pom2::ZipChip::kResetSlotSpk);
        // Disabled: stock whatever $C05D holds; $C05B brings the set speed back.
        m.memWrite(0xC05A, 0x00);
        expect(m.cpuSpeedMultiplier() == 1.0 && zip.speedRegister() == 0x84, "disabled: stock, $C05D kept");
        m.memWrite(0xC05B, 0x00);
        expect(std::fabs(m.cpuSpeedMultiplier() - slowMul) < 1e-9, "$C05B: the set speed again");
    }
    const long belowStock = burnFrame(c);
    expect(std::fabs(double(belowStock) / double(cpf) - (2000000.0 / 3.0) / kStockHz) < 0.02,
           "$84: a 0.6667 MHz frame");
    {
        auto st = c.lockState();
        Memory& m = st.memory();
        m.memWrite(0xC05D, 0x80);                       // no row in Table 3: [F]
        expect(std::fabs(m.cpuSpeedMultiplier() - 1000000.0 / kStockHz) < 1e-9,
               "$80 runs at Clk/4 = 1.0000 MHz (POM2's reading)");
        m.memWrite(0xC05D, 0xC8);
        expect(std::fabs(m.cpuSpeedMultiplier() - 1000000.0 / kStockHz) < 1e-9, "$C8 = 1.0000 MHz");
        // Locked, a $C05D write reaches only the motherboard.
        m.memWrite(0xC05A, 0xA5);
        m.memWrite(0xC05D, 0x00);
        expect(zip.speedRegister() == 0xC8 &&
               std::fabs(m.cpuSpeedMultiplier() - 1000000.0 / kStockHz) < 1e-9,
               "locked: a $C05D write does not change the speed");
        unlock(m);
        m.memWrite(0xC05D, 0x00);
        expect(zip.speedRegister() == 0x00 &&
               std::fabs(m.cpuSpeedMultiplier() - pom2::ZipChip::kFastHz / kStockHz) < 1e-9,
               "unlocked again: $00 = 4.0000 MHz");
    }
    // The controller applies a speed (the beam's clock ratio included) at the
    // next slice; these writes were made under the lock, outside any slice.
    const long backToFour = burnFrame(c);
    expect(std::fabs(double(backToFour) / double(cpf) - pom2::ZipChip::kFastHz / kStockHz) < 0.02,
           "$00: a 4 MHz frame again");
}

// The snapshot blob: version 2 carries $C05D; version 1 (no byte) loads at
// $00, the 4 MHz such a machine was running at.
void snapshotVersions()
{
    auto unlockChip = [](pom2::ZipChip& z) { for (int i = 0; i < 4; ++i) z.ioWrite(0x5A, 0x5A, 0); };
    pom2::ZipChip a;
    a.onReset(0);
    unlockChip(a);
    a.ioWrite(0x5D, 0xC8, 0);
    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    expect(blob.size() == 22 && blob[4] == 2 && blob[5] == 0 && blob[21] == 0xC8,
           "version 2: the $C05D byte at the end");
    pom2::ZipChip b;
    expect(b.loadSnapshotState(blob.data(), blob.size()) && b.speedRegister() == 0xC8 && b.unlocked(),
           "version 2 round trip keeps $C05D");

    std::vector<uint8_t> v1(blob.begin(), blob.end() - 1);
    v1[4] = 1;
    pom2::ZipChip d;
    d.onReset(0);
    unlockChip(d);
    d.ioWrite(0x5D, 0x84, 0);
    expect(d.loadSnapshotState(v1.data(), v1.size()) && d.speedRegister() == 0x00 && d.unlocked(),
           "a version 1 blob loads, at $C05D = $00");

    std::vector<uint8_t> shortV2(blob.begin(), blob.end() - 1);   // version 2, byte missing
    expect(!d.validateSnapshotState(shortV2.data(), shortV2.size()), "a short version 2 blob is refused");
    auto v3 = blob;
    v3[4] = 4;
    expect(!d.validateSnapshotState(v3.data(), v3.size()), "an unknown version is refused");

    // $C05D at its reset value: the writer keeps version 1, byte for byte the
    // layout 1.3.3 and older write and require (version == 1), so their
    // sessions with a Zip or a //c Plus stay readable there.
    pom2::ZipChip r;
    r.onReset(0);
    unlockChip(r);
    r.ioWrite(0x5C, 0x67, 0);
    std::vector<uint8_t> resetBlob;
    r.appendSnapshotState(resetBlob);
    const std::vector<uint8_t> expectedV1 = {
        0x5A, 0x50, 0x49, 0x50,          // 'ZPIP', little-endian u32
        0x01, 0x00,                      // version 1
        0x01,                            // unlocked
        0x00,                            // unlock stage
        0x01,                            // fast (boot fast by default)
        0x00,                            // delays enabled
        0x67,                            // slot/speaker mask
        0x40,                            // game I/O
        0x01,                            // boot fast
        0, 0, 0, 0, 0, 0, 0, 0,          // no slow window
    };
    expect(resetBlob == expectedV1, "reset speed: the version 1 blob, the old layout exactly");
    pom2::ZipChip rb;
    expect(rb.loadSnapshotState(resetBlob.data(), resetBlob.size()) && rb.speedRegister() == 0x00 &&
           rb.unlocked() && rb.slotSpeakerMask() == 0x67, "…and it round-trips");
    r.ioWrite(0x5D, 0x00, 0);            // written, but still the reset value
    std::vector<uint8_t> again;
    r.appendSnapshotState(again);
    expect(again == expectedV1, "$C05D written back to $00: still version 1");

    // The //c Plus's CGGA given a socket Zip's blob (boot-fast byte 0) takes
    // the reset state: 4 MHz whatever $C05D the blob holds.
    pom2::ZipChip socketZip;
    socketZip.setBootFast(false);
    socketZip.onReset(0);
    unlockChip(socketZip);
    socketZip.ioWrite(0x5D, 0x84, 0);
    std::vector<uint8_t> foreign;
    socketZip.appendSnapshotState(foreign);
    pom2::ZipChip cgga;
    cgga.setSoldered(true);
    expect(cgga.loadSnapshotState(foreign.data(), foreign.size()) && cgga.speedRegister() == 0x00 &&
           cgga.fast(), "a //c Plus given a socket Zip's blob: reset state, 4 MHz");
}
// One PHX ($DA) at $0300. A 65C02 pushes X; an NMOS 6502 runs a one-byte
// NOP there (M6502::applyDispatch).
bool phxPushes(Memory& m, M6502& cpu)
{
    m.memWrite(0x0300, 0xDA);
    m.memWrite(0x01FF, 0x00);
    cpu.setProgramCounter(0x0300);
    cpu.setStackPointer(0xFF);
    cpu.setXRegister(0x77);
    cpu.step();
    return cpu.getStackPointer() == 0xFE && m.memRead(0x01FF) == 0x77;
}

// The chip in a ][+ on the live machine (ZipChip.h § Machines): [B] ZIP CHIP
// Instruction Manual (1987) p. 5, "Installing the ZIP CHIP in an Apple //
// Plus". Registers, speed, the $C05E byte, the language card, the slot
// window, and both resets, which a ][+ path used not to pass to the chip.
void appleIIPlus()
{
    const long cpf = POM2_TIMING_NTSC.cyclesPerFrame;
    const double fastMul = pom2::ZipChip::kFastHz / kStockHz;
    EmulationController c;
    c.setCyclesPerFrame(cpf);
    c.setVideoStandard(VideoStandard::NTSC);
    {
        auto st = c.lockState();
        st.memory().setIIEMode(false);
        st.cpu().setCpuMode(M6502::CpuMode::NMOS);
        for (uint16_t a = 0x0800; a < 0x0900; ++a) st.memory().memWrite(a, 0xEA);
        st.memory().memWrite(0x0900, 0x4C);
        st.memory().memWrite(0x0901, 0x00);
        st.memory().memWrite(0x0902, 0x08);
        st.cpu().setProgramCounter(0x0800);
    }
    c.setZipChipInstalled(true);
    c.setMode(EmulationController::Mode::Running);
    pom2::ZipChip& zip = c.zipChip();
    {
        auto st = c.lockState();
        expect(std::fabs(st.memory().cpuSpeedMultiplier() - fastMul) < 1e-9, "][+: the 4 MHz multiplier");
        expect(st.cpu().effectiveCpuMode() == M6502::CpuMode::CMOS &&
               st.cpu().getCpuMode() == M6502::CpuMode::NMOS,
               "][+: the chip's 65C02 runs the program; the machine's own CPU stays NMOS");
    }
    const long fast = burnFrame(c);
    expect(std::fabs(double(fast) / double(cpf) - fastMul) < 0.02, "][+: a 4 MHz frame");
    {
        auto st = c.lockState();
        Memory& m = st.memory();
        unlock(m);
        expect(zip.unlocked(), "][+: four $5A writes unlock");
        expect((m.memRead(0xC05B) & 0x13) == 0x03, "][+: $C05B status = fast, 64 KB");
        // No //e paging switches: STA $C001/$C003/$C005/$C009 latch nothing.
        for (const uint16_t a : {uint16_t{0xC001}, uint16_t{0xC003}, uint16_t{0xC005}, uint16_t{0xC009}})
            m.memWrite(a, 0x00);
        expect((m.memRead(0xC05E) & 0xF0) == 0x00, "][+: $C05E bits 4-7 read 0");
        (void)m.memRead(0xC057);
        expect((m.memRead(0xC05E) & 0x08) == 0x08, "][+: $C05E bit 3 follows HIRES on");
        (void)m.memRead(0xC056);
        expect((m.memRead(0xC05E) & 0x08) == 0x00, "][+: $C05E bit 3 follows HIRES off");
        // The language card under the chip: $C083 twice maps bank 2 RAM.
        (void)m.memRead(0xC083); (void)m.memRead(0xC083);
        m.memWrite(0xD000, 0x5A);
        expect(m.memRead(0xD000) == 0x5A, "][+: $C083 twice maps the language card's RAM");
        expect((m.memRead(0xC05E) & 0x03) == 0x00, "][+: $C05E bits 0-1 = bank 2, RAM read");
        (void)m.memRead(0xC08B); (void)m.memRead(0xC08B);
        expect((m.memRead(0xC05E) & 0x03) == 0x02, "][+: $C05E bit 1 = bank 1");
        (void)m.memRead(0xC081);
        expect((m.memRead(0xC05E) & 0x01) == 0x01, "][+: $C05E bit 0 = ROM read");
        // Slot 6 is in the reset mask $E4: a 52 ms window at stock.
        (void)m.memRead(0xC0E0);
        expect(zip.delayActive(m.getCycleCounter()) && m.cpuSpeedMultiplier() == 1.0,
               "][+: a $C0E0 access opens the slot window");
        expect((m.memRead(0xC05B) & 0x08) == 0x08, "][+: $C05B bit 3 = delay active");
        m.advanceCycles(static_cast<int>(0.053 * kStockHz));
        expect(std::fabs(m.cpuSpeedMultiplier() - fastMul) < 1e-9, "][+: 52 ms later, 4 MHz again");
        m.memWrite(0xC05C, 0x00);
        m.memWrite(0xC05D, 0x84);
    }
    // Both resets reach the chip on a ][+ (Memory::resetSoftSwitchesWarm).
    c.softReset();
    expect(!zip.unlocked() && zip.slotSpeakerMask() == pom2::ZipChip::kResetSlotSpk &&
           zip.speedRegister() == pom2::ZipChip::kResetSpeed, "][+: Ctrl-Reset re-locks the chip, mask $E4");
    {
        auto st = c.lockState();
        unlock(st.memory());
        st.memory().memWrite(0xC05C, 0x00);
    }
    c.hardReset();
    expect(!zip.unlocked() && zip.slotSpeakerMask() == pom2::ZipChip::kResetSlotSpk,
           "][+: a hard reset re-locks the chip, mask $E4");
    {
        auto st = c.lockState();
        expect(st.cpu().effectiveCpuMode() == M6502::CpuMode::CMOS, "][+: still the 65C02 after the resets");
    }
    c.setZipChipInstalled(false);
    auto st = c.lockState();
    expect(st.memory().cpuSpeedMultiplier() == 1.0 &&
           st.cpu().effectiveCpuMode() == M6502::CpuMode::NMOS, "][+: the chip out, the NMOS 6502 back");
}

// The CPU in the socket, on a bare Memory: a ][+ and an unenhanced //e
// execute 65C02 code while the chip is decoded ([B] 1987 manual Table 1
// p. 18), apart from the TransWarp's substitute (neither clears the other).
void cpuInTheSocket()
{
    using Mode = M6502::CpuMode;
    for (const bool iie : {false, true}) {
        Memory m;
        M6502 cpu(&m);
        m.setCpu(&cpu);
        cpu.setNcr65C02(true);                        // as EmulationController
        m.setIIEMode(iie);                            // no //c ROM: a //e when on
        cpu.setCpuMode(Mode::NMOS);
        expect(!phxPushes(m, cpu), "no Zip: PHX is a NOP on the NMOS 6502");
        pom2::ZipChip zip;
        zip.onReset(0);
        m.setCpuSocketAccelerator(&zip);
        expect(cpu.effectiveCpuMode() == Mode::CMOS && cpu.getCpuMode() == Mode::NMOS,
               iie ? "unenhanced //e + Zip: 65C02 dispatch, own CPU NMOS" : "][+ + Zip: 65C02 dispatch, own CPU NMOS");
        expect(cpu.instructionSet() == pom2::Cpu6502Set::Ncr65C02, "the debugger decodes the chip's set");
        expect(phxPushes(m, cpu), "with a Zip PHX pushes X");
        unlock(m);
        m.memWrite(0xC05A, 0x00);                     // disabled by the program
        expect(!zip.fast() && cpu.effectiveCpuMode() == Mode::CMOS,
               "a disabled Zip is still the 65C02 in the socket");
        cpu.setCpuMode(Mode::NMOS);                   // a profile switch's step 6b
        expect(cpu.effectiveCpuMode() == Mode::CMOS, "setCpuMode keeps the socket's 65C02");
        {   // A TransWarp engaged, halted, then pulled: the Zip's stays.
            auto tw = std::make_unique<pom2::TranswarpCard>(3);
            tw->setMemory(&m);
            m.slotBus().plug(3, std::move(tw));
            expect(cpu.cmosSubstitute(), "the TransWarp's own substitute");
            m.memWrite(0xC074, 3);
            expect(!cpu.cmosSubstitute() && cpu.effectiveCpuMode() == Mode::CMOS,
                   "a halted TransWarp leaves the Zip's 65C02");
            m.slotBus().plug(3, nullptr);
            expect(cpu.effectiveCpuMode() == Mode::CMOS, "a TransWarp pulled leaves the Zip's 65C02");
        }
        m.setCpuSocketAccelerator(nullptr);
        expect(cpu.effectiveCpuMode() == Mode::NMOS && !phxPushes(m, cpu), "the Zip out: NMOS again");
        {   // And the other way: the Zip leaving does not clear the card's.
            auto tw = std::make_unique<pom2::TranswarpCard>(3);
            tw->setMemory(&m);
            m.slotBus().plug(3, std::move(tw));
            m.setCpuSocketAccelerator(&zip);
            m.setCpuSocketAccelerator(nullptr);
            expect(cpu.effectiveCpuMode() == Mode::CMOS, "the Zip out: the engaged TransWarp's 65C02 stays");
            m.slotBus().plug(3, nullptr);
            expect(cpu.effectiveCpuMode() == Mode::NMOS, "both gone: NMOS");
        }
        // The machine changing under a seated chip re-derives it.
        m.setCpuSocketAccelerator(&zip);
        m.setIIEMode(!iie);
        expect(cpu.effectiveCpuMode() == Mode::CMOS, "setIIEMode: still decoded, still the 65C02");
        m.setCpuSocketAccelerator(nullptr);
    }
    // The //c Plus's soldered CGGA drives the board's own 65C02: no substitute.
    pom2::ZipChip cgga;
    cgga.setSoldered(true);
    expect(!cgga.runsOwn65C02() && cgga.fitsAppleII(), "the //c Plus CGGA is not a socket CPU");
}
} // namespace

// A slot accelerator that is always fast, for the speed arbitration.
struct FastSlotStub : SlotPeripheral {
    std::string_view name() const override { return "fast slot stub"; }
    double cpuSpeedMultiplier() const override { return 3.6; }
};

// [B] The manual p. 24 (ZipChip.h § Register interface): an unlocked write to
// $C058-$C05F moves the annunciator only while the code is not in the cache.
void cachedWrites()
{
    for (const bool soldered : {false, true}) {
        Memory m;
        M6502 cpu(&m);
        m.setCpu(&cpu);
        m.setIIEMode(true);
        pom2::ZipChip zip;
        zip.setSoldered(soldered);
        m.setCpuSocketAccelerator(&zip);
        // One run of `op` $C0xx at `pc` with the switch cleared first, by the
        // board alone; true if the access moved it.
        struct Switch { uint8_t set, clear; bool (*on)(const Memory&); };
        const Switch an0{0x59, 0x58, [](const Memory& x) { return x.getDisplayState().an0; }};
        const Switch an2{0x5D, 0x5C, [](const Memory& x) { return x.getDisplayState().an2; }};
        const Switch an3{0x5F, 0x5E, [](const Memory& x) { return x.getDisplayState().an3; }};
        const Switch gfx{0x50, 0x51, [](const Memory& x) { return !x.getDisplayState().textMode; }};
        auto moves = [&](uint16_t pc, const Switch& s, uint8_t op = 0x8D) {
            m.setCpuSocketAccelerator(nullptr);
            (void)m.memRead(static_cast<uint16_t>(0xC000 + s.clear));
            m.setCpuSocketAccelerator(&zip);
            const uint8_t code[] = {op, s.set, 0xC0};
            for (int i = 0; i < 3; ++i) m.memWrite(static_cast<uint16_t>(pc + i), code[i]);
            cpu.setAccumulator(s.set == 0x5F ? 0x40 : 0x00);   // the chip's own reset values
            cpu.setProgramCounter(pc);
            cpu.step();
            return s.on(m);
        };
        expect(moves(0x0800, an2) && moves(0x0800, an2), "locked: every write reaches the board");
        unlock(m);
        expect(zip.unlocked(), "unlocked");
        expect(moves(0x0800, an2), "unlocked, first pass: fetched from the Apple, the write acts");
        if (soldered) {
            expect(moves(0x0800, an2), "//c Plus: unlocked writes reach the board, cached or not");
            continue;
        }
        expect(!moves(0x0800, an2), "unlocked, second pass: from the cache, the write stays in the chip");
        expect(moves(0x0810, an3) && !moves(0x0810, an3), "$C05F too");
        expect(!moves(0x0800, an2), "and the first instruction is still remembered");
        expect(moves(0x0806, an3, 0xAD) && !moves(0x0806, an3, 0xAD), "a read follows the same rule");
        expect(moves(0x0809, gfx) && moves(0x0809, gfx), "$C050 is no register of the chip's");
        expect(moves(0x080C, an0) && moves(0x080C, an0), "nor is $C059: the manual names $C05A-$C05F");
        expect(moves(0x0820, an2) && moves(0x0800, an2) && !moves(0x0800, an2),
               "another instruction in the same entry is not taken for this one");

        // The host's writes are no instruction, wherever the CPU is parked.
        for (int i = 0; i < 3; ++i) {
            m.setUnattributedAccess(true);
            m.memWrite(0xC05E, 0);
            expect(!m.getDisplayState().an3, "the host's $C05E reaches the board");
            m.memWrite(0xC05F, 0x40);
            m.setUnattributedAccess(false);
            expect(m.getDisplayState().an3, "the host's $C05F reaches the board");
        }

        // $C05F bit 7: language card memory is not cached.
        (void)m.memRead(0xC083);
        (void)m.memRead(0xC083);
        expect(moves(0xD01A, an2) && !moves(0xD01A, an2), "language card code is cached at reset");
        m.memWrite(0xC05F, 0xC0);
        expect(moves(0xD01A, an2) && moves(0xD01A, an2), "$C05F bit 7: it is not");
        m.memWrite(0xC05F, 0x40);

        // The state carries what the cache knows.
        expect(!moves(0x0800, an2), "still cached");
        std::vector<uint8_t> blob;
        zip.appendSnapshotState(blob);
        zip.onReset(0);
        for (int i = 0; i < 4; ++i) m.memWrite(0xC05A, 0x5A);
        expect(moves(0x0800, an2), "a reset empties the cache");
        zip.onReset(0);
        expect(zip.loadSnapshotState(blob.data(), blob.size()), "the blob loads");
        expect(!moves(0x0800, an2), "a restored chip still has the code in its cache");
        blob.pop_back();
        expect(!zip.validateSnapshotState(blob.data(), blob.size()), "a short version 3 blob is refused");

        // A slow window fetches from the Apple; so does a stopped chip.
        (void)m.memRead(0xC0E0);
        expect(zip.delayActive(m.getCycleCounter()) && moves(0x0800, an2), "in a slow window the write acts");
        m.advanceCycles(400000);
        expect(!moves(0x0800, an2), "the window over, from the cache again");
        m.memWrite(0xC05A, 0x00);
        expect(!zip.fast() && moves(0x0810, an3), "a disabled chip sends the write on");
    }
}

int main()
{
    EmulationController c;
    c.setCyclesPerFrame(POM2_TIMING_NTSC.cyclesPerFrame);
    c.setVideoStandard(VideoStandard::NTSC);
    const double fastMul = pom2::ZipChip::kFastHz / 1022727.0;
    {
        auto st = c.lockState();
        st.memory().setIIEMode(true);
        for (uint16_t a = 0x0800; a < 0x0900; ++a) st.memory().memWrite(a, 0xEA);
        st.memory().memWrite(0x0900, 0x4C);
        st.memory().memWrite(0x0901, 0x00);
        st.memory().memWrite(0x0902, 0x08);
        st.cpu().setProgramCounter(0x0800);
    }
    c.setZipChipInstalled(true);
    c.setMode(EmulationController::Mode::Running);
    pom2::ZipChip& zip = c.zipChip();

    {
        auto st = c.lockState();
        Memory& m = st.memory();
        expect(!zip.unlocked() && zip.fast(), "power-up: locked and fast");
        expect(std::fabs(m.cpuSpeedMultiplier() - fastMul) < 1e-9, "4 MHz multiplier");

        // ── Locked: no register access, annunciators intact ──────────────
        m.memWrite(0xC05A, 0x00);                       // would be "stop" unlocked
        expect(zip.fast(), "locked: $C05A write does not stop the chip");
        m.memWrite(0xC05C, 0x00);
        expect(zip.slotSpeakerMask() == pom2::ZipChip::kResetSlotSpk, "locked: mask untouched");
        (void)m.memRead(0xC059);
        expect(m.getDisplayState().an0, "locked: read $C059 sets AN0");
        (void)m.memRead(0xC058);
        expect(!m.getDisplayState().an0, "locked: read $C058 clears AN0");

        // ── Unlock, interrupted then complete ────────────────────────────
        m.memWrite(0xC05A, 0x5A); m.memWrite(0xC05A, 0x5A);
        m.memWrite(0xC030, 0x00);                       // another write in between
        m.memWrite(0xC05A, 0x5A); m.memWrite(0xC05A, 0x5A);
        expect(!zip.unlocked(), "an intervening write cancels the unlock");
        // ...and so does one to RAM or the stack ([A by report] ZIPTEST test
        // 5, ZipChip.h), on the //e and the ][ write paths alike.
        for (const bool iie : {true, false}) {
            m.setIIEMode(iie);
            for (const uint16_t between : {uint16_t{0x0300}, uint16_t{0x01FF}, uint16_t{0xD000}}) {
                m.memWrite(0xC05A, 0xA5);               // locked, count at zero
                m.memWrite(0xC05A, 0x5A); m.memWrite(0xC05A, 0x5A);
                m.memWrite(between, 0x77);
                if (between < 0xC000)
                    expect(m.memRead(between) == 0x77, "the write between still lands");
                m.memWrite(0xC05A, 0x5A); m.memWrite(0xC05A, 0x5A);
                expect(!zip.unlocked(), iie ? "//e: a RAM write cancels the unlock"
                                            : "][: a RAM write cancels the unlock");
                m.memWrite(0x0300, 0x00);
            }
        }
        m.setIIEMode(true);
        unlock(m);
        expect(zip.unlocked(), "four $5A writes unlock");

        expect(m.memRead(0xC058) == 0xC0, "unlocked: $C058 reads $C0");
        expect(m.memRead(0xC05C) == pom2::ZipChip::kResetSlotSpk, "unlocked: $C05C reads the mask");
        expect((m.memRead(0xC05B) & 0x13) == 0x03, "unlocked: $C05B status = fast, 64 KB cache");
        expect((m.memRead(0xC05E) & 0x01) == 0x01, "unlocked: $C05E bit 0 = LC reads ROM");
        // $C05B bit 5 is "LC caching disabled" ($C05F bit 7), not the paddle
        // delay the paper manual p. 22 makes it (ZipChip.h § divergences).
        expect((m.memRead(0xC05B) & 0x20) == 0x00, "$C05B bit 5 = 0 at reset ($40)");
        m.memWrite(0xC05F, 0x80);                       // LC cache off, paddle delay off
        expect((m.memRead(0xC05B) & 0x20) == 0x20, "$C05B bit 5 follows $C05F bit 7");
        m.memWrite(0xC05F, 0x40);                       // back to the reset value
        expect((m.memRead(0xC05B) & 0x20) == 0x00, "$C05B bit 5 ignores $C05F bit 6");

        // Unlocked + fast: a READ of $C059 skips the annunciator...
        (void)m.memRead(0xC059);
        expect(!m.getDisplayState().an0, "unlocked+fast: read $C059 skips AN0");
        // ...a WRITE does not, the first time its instruction runs
        // (cachedWrites() has the rest).
        st.cpu().setProgramCounter(0x0810);
        m.memWrite(0xC059, 0x00);
        expect(m.getDisplayState().an0, "unlocked: write $C059 still sets AN0");

        // ── Speed control ────────────────────────────────────────────────
        m.memWrite(0xC05A, 0x00);
        expect(!zip.fast() && m.cpuSpeedMultiplier() == 1.0, "$C05A stops: 1x");
        expect((m.memRead(0xC05B) & 0x10) == 0x10, "$C05B status bit 4 = disabled");
        // Slow + unlocked: the annunciator read is NOT skipped.
        (void)m.memRead(0xC058);
        expect(!m.getDisplayState().an0, "unlocked+slow: read $C058 clears AN0");
    }
    const long slowCycles = burnFrame(c);
    {
        auto st = c.lockState();
        st.memory().memWrite(0xC05B, 0x00);
        expect(zip.fast(), "$C05B goes");
    }
    const long fastCycles = burnFrame(c);
    std::printf("frame: %ld cycles stopped, %ld cycles fast (x%.3f), clock %.0f Hz\n",
                slowCycles, fastCycles, double(fastCycles) / double(slowCycles),
                c.emulatedCpuClockHz());
    expect(std::abs(slowCycles - POM2_TIMING_NTSC.cyclesPerFrame) < 64, "stopped: a stock frame");
    expect(std::fabs(double(fastCycles) / double(POM2_TIMING_NTSC.cyclesPerFrame) - fastMul) < 0.02, "fast: a 4 MHz frame");
    expect(std::fabs(c.emulatedCpuClockHz() - 4000000.0) < 2.0, "devices told 4 MHz");

    speedTable();
    speedRegisterLive(c, zip);
    cachedWrites();

    {
        // ── $C05B bit 7 is PH0/1024: the crystal's clock, not the 6502's ──
        // MAME apple2e.cpp:2266 `machine().time().as_ticks(1M_CLOCK / 512)`.
        // POM2 tapped the CPU cycle counter, so at 4 MHz the bit toggled
        // 3.9x too often and a loop timed against it measured 1 MHz.
        auto st = c.lockState();
        Memory& m = st.memory();
        expect(zip.fast() && m.cpuSpeedMultiplier() > 3.0, "bit-7 probe: running fast");
        int edges = 0;
        uint8_t last = m.memRead(0xC05B) & 0x80;
        for (int i = 0; i < 128; ++i) {                 // 128 x 64 = 8192 CPU cycles
            m.advanceCycles(64);
            const uint8_t b = m.memRead(0xC05B) & 0x80;
            if (b != last) ++edges;
            last = b;
        }
        // 8192 CPU cycles at 3.91x = ~2095 stock cycles = ~4 edges of 512;
        // the CPU-clock tap gave 16.
        std::printf("$C05B bit 7: %d edges over 8192 fast CPU cycles\n", edges);
        expect(edges >= 3 && edges <= 5, "$C05B bit 7 toggles every 512 STOCK cycles");
    }

    {
        auto st = c.lockState();
        Memory& m = st.memory();
        // ── Slot slow-down: slot 6 is in the reset mask ($E4) ────────────
        (void)m.memRead(0xC0E0);
        const uint64_t now = m.getCycleCounter();
        expect(zip.delayActive(now) && m.cpuSpeedMultiplier() == 1.0, "slot 6 access slows down");
        expect((m.memRead(0xC05B) & 0x08) == 0x08, "$C05B bit 3 = delay active");
        m.advanceCycles(static_cast<int>(0.053 * 1022727));
        expect(m.cpuSpeedMultiplier() > 3.0, "52 ms later the chip is fast again");
        (void)m.memRead(0xC090);                    // slot 1: not in the mask
        expect(m.cpuSpeedMultiplier() > 3.0, "slot 1 is not slowed under $E4");
        {
            // A window opened while the chip is DISABLED still has an end
            // the slice must stop at: a $C05B inside it brings 4 MHz back
            // there, not where the host's tick falls (bug hunt 2026-12-17).
            unlock(m);
            m.memWrite(0xC05A, 0x00);                // disable
            expect(!zip.fast(), "disabled");
            (void)m.memRead(0xC0E0);                 // opens a 52 ms window
            const uint64_t t = m.getCycleCounter();
            expect(zip.speedChangeAt(t) != pom2::CpuSocketAccelerator::kNoChange,
                   "a disabled chip's window still names its end");
            m.memWrite(0xC05B, 0x00);                // enable inside it
            expect(zip.fast() && m.cpuSpeedMultiplier() == 1.0, "enabled, still in the window");
            m.advanceCycles(static_cast<int>(0.053 * 1022727));
        }
        // PTRIG opens the paddle delay on a WRITE too: MAME c000_w calls
        // do_io for $C070, where the delay lives (bug hunt 2026-10-23).
        m.memWrite(0xC070, 0x00);
        expect(m.cpuSpeedMultiplier() == 1.0, "STA $C070 slows down for the paddles");
        m.advanceCycles(static_cast<int>(0.006 * 1022727));
        expect(m.cpuSpeedMultiplier() > 3.0, "5 ms later the chip is fast again");
        // A shorter window does not end a longer one ([B] IIc Technical
        // Reference 2nd ed. p. 330 and ZIP.MANUAL, ZipChip.cpp tempDelay):
        // a PTRIG 1 ms into a slot window leaves it at 52 ms.
        (void)m.memRead(0xC0E0);                    // 52 ms
        m.advanceCycles(static_cast<int>(0.001 * 1022727));
        (void)m.memRead(0xC070);                    // paddles: 5 ms from now
        m.advanceCycles(static_cast<int>(0.006 * 1022727));
        expect(m.cpuSpeedMultiplier() == 1.0, "a PTRIG event does not end the slot window");
        {
            // Saved inside the window, the chip resumes in it and leaves it
            // at the same cycle.
            const uint64_t t = m.getCycleCounter();
            std::vector<uint8_t> blob;
            zip.appendSnapshotState(blob);
            pom2::ZipChip resumed;
            expect(resumed.loadSnapshotState(blob.data(), blob.size()), "the blob loads");
            resumed.boundRestoredDeadline(t);
            expect(resumed.delayActive(t) && resumed.speedChangeAt(t) == zip.speedChangeAt(t),
                   "a state saved inside a window resumes in it");
        }
        m.advanceCycles(static_cast<int>(0.044 * 1022727));
        expect(m.cpuSpeedMultiplier() == 1.0, "51 ms after the slot access: still slow");
        // ...and an event near the end extends it: PTRIG at 51 ms, 56 ms.
        (void)m.memRead(0xC070);
        m.advanceCycles(static_cast<int>(0.003 * 1022727));
        expect(m.cpuSpeedMultiplier() == 1.0, "a PTRIG near the end carries past it");
        m.advanceCycles(static_cast<int>(0.003 * 1022727));
        expect(m.cpuSpeedMultiplier() > 3.0, "then the chip is fast again");
        // A TransWarp DMA-halts the socket CPU: with one running, ITS speed
        // is the machine's, not the product with the Zip's (~14x).
        {
            m.advanceCycles(static_cast<int>(0.06 * 1022727));
            const double zipOnly = m.cpuSpeedMultiplier();
            m.slotBus().plug(3, std::make_unique<FastSlotStub>());
            expect(m.cpuSpeedMultiplier() == 3.6 && zipOnly > 3.0,
                   "a TransWarp and a Zip multiplied their speeds");
            m.slotBus().plug(3, nullptr);
        }
        // A real TransWarp holds the socket CPU from reset to $C074 = 3 —
        // SLOW included. The Zip used to take over at ~3.9x the moment the
        // card dropped to 1 MHz, and with both fast the stock-time mapping
        // (paddles, IWM) was divided by the two speeds.
        {
            auto tw = std::make_unique<pom2::TranswarpCard>(3);
            tw->setMemory(&m);
            pom2::TranswarpCard* card = tw.get();
            m.slotBus().plug(3, std::move(tw));
            expect(card->holdsHostCpu() && m.slotBus().acceleratorHoldsCpu(),
                   "a TransWarp holds the CPU from its reset");
            expect(m.cpuSpeedMultiplier() == pom2::TranswarpCard::kFullSpeed,
                   "TransWarp + Zip, both fast: the card's speed");
            uint64_t latch = m.paddleNow();
            m.advanceCycles(3313);          // 1000 Apple cycles at 53/16
            expect(m.stockSinceCycle(latch) == 1000,
                   "both fast: stock time was divided by the Zip AND the TransWarp");
            m.memWrite(0xC074, 1);                  // the card asks for 1 MHz
            expect(card->holdsHostCpu() && m.cpuSpeedMultiplier() == 1.0,
                   "a slow TransWarp handed the machine to the Zip's 3.9x");
            latch = m.paddleNow();      // the bus access's cycle, as $C070 stores it
            m.advanceCycles(1000);
            expect(m.stockSinceCycle(latch) == 1000,
                   "a slow TransWarp: a cycle is a stock cycle, not the Zip's");
            m.memWrite(0xC074, 3);                  // halt: the bus goes back
            m.advanceCycles(static_cast<int>(0.06 * 1022727));
            expect(!card->holdsHostCpu() && m.cpuSpeedMultiplier() > 3.0,
                   "$C074 = 3 hands the machine back to the socket chip");
            m.slotBus().plug(3, nullptr);
        }
        // $C05E bit 7 disables the delays.
        m.memWrite(0xC05E, 0x80);
        (void)m.memRead(0xC0E0);
        expect(m.cpuSpeedMultiplier() > 3.0, "$C05E bit 7 disables the delays");
        // With the paddle slow-down off the chip stays fast through a PTRIG,
        // and the 558 still times in REAL time (an RC network, ~10.8 us a
        // count, MAME apple2e.cpp:1007): paddle 100 is ~1100 stock cycles,
        // ~4300 at 3.9x. Counted in CPU cycles it ran out ~4x early.
        m.setPaddle(0, 100);
        m.memWrite(0xC070, 0x00);
        m.advanceCycles(2200);                      // ~560 stock cycles
        expect((m.memRead(0xC064) & 0x80) != 0,
               "a fast Zip ran the paddle timer out in CPU time");
        m.advanceCycles(4000);
        expect((m.memRead(0xC064) & 0x80) == 0, "...and it still ends");

        // ── Lock, then reset ─────────────────────────────────────────────
        m.memWrite(0xC05A, 0xA5);
        expect(!zip.unlocked(), "$A5 locks");
        const uint8_t v = m.memRead(0xC05C);
        (void)v;   // floating bus: not asserted, only that the chip let go
        expect(!zip.unlocked(), "a read does not unlock");
        unlock(m);
        m.memWrite(0xC05D, 0x84);                   // 0.6667 MHz, for the reset
        m.memWrite(0xC05A, 0x00);
    }
    c.softReset();
    expect(!zip.unlocked() && zip.fast(), "reset re-locks and boots fast");
    expect(zip.speedRegister() == pom2::ZipChip::kResetSpeed && zip.setSpeedHz() == pom2::ZipChip::kFastHz,
           "reset puts $C05D back to $00: 4 MHz");
    {
        // The same chip once the machine is a ][+ (setIIEMode(false), as a
        // profile switch does): decoded there too (ZipChip.h § Machines).
        // Until 2026-12-22 a ][+ never saw it.
        auto st = c.lockState();
        st.memory().setIIEMode(false);
        expect(std::fabs(st.memory().cpuSpeedMultiplier() - fastMul) < 1e-9, "][+: still 4 MHz");
        unlock(st.memory());
        expect(zip.unlocked(), "][+: $C05A reaches the chip");
        st.memory().memWrite(0xC05A, 0xA5);
    }
    c.setZipChipInstalled(false);

    appleIIPlus();
    cpuInTheSocket();

    // A restored slow-down deadline lies at most a second past the restored
    // counter: a hand-made state with a huge one held the machine near
    // 1 MHz until RESET (bug hunt 2026-12-09).
    {
        pom2::ZipChip chip;
        chip.onReset(0);
        std::vector<uint8_t> blob;
        chip.appendSnapshotState(blob);
        // slowUntil_ is bytes 13-20 (ZipChip.cpp appendSnapshotState; the
        // $C05D byte of version 2 follows it).
        for (std::size_t i = 13; i < 21; ++i) blob[i] = 0xFF;
        expect(chip.loadSnapshotState(blob.data(), blob.size()), "the blob loads");
        expect(chip.delayActive(1000), "a raw restore keeps the absurd deadline");
        chip.boundRestoredDeadline(1000);
        expect(!chip.delayActive(1000), "bounded: the slow-down ends at the restored counter");
    }

    snapshotVersions();

    std::printf("zip_chip: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
