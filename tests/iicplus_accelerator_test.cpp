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

// The //c Plus's built-in accelerator, driven by its own ROM.
//
// The machine's 4 MHz is the CGGA, a licensed Zip that answers the Zip's
// registers (MAME apple2e.cpp header: fast = $08 → $C05B, normal = $08 →
// $C05A, unlock = $5A ×4, lock = $A5). POM2 seats a ZipChip on the profile
// (EmulationController::installSocketAccelerator) on a 1× budget, and the
// real ROM does the rest at every reset: unlock, fast, slot mask, lock —
// then `LDA $C000 / STA $CE04 … CMP #$9B` ($FD82, $FDD3): Esc held through
// the reset puts it back to 1 MHz. Until 2026-10-21 the profile was a fixed
// 4× budget and Esc did nothing.

#include "EmulationController.h"
#include "IWMDevice.h"
#include "LironCard.h"
#include "M6502.h"
#include "Memory.h"
#include "ResourcePaths.h"
#include "ZipChip.h"

#include <array>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

namespace {
int failures = 0;
void expect(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL: %s\n", what); ++failures; }
}
void runFrames(EmulationController& c, int n)
{
    for (int i = 0; i < n; ++i) c.tickFrame();
}
} // namespace

int main()
{
    const std::string rom = pom2::findResource("roms/apple2cp.rom");
    if (rom.empty()) {
        // 77, not 0: this gates the WHOLE test — the CGGA 4 MHz model,
        // cpuSpeedMultiplier() after reset, "Esc held at reset -> 1 MHz",
        // the pre-2026-10-21 snapshot compatibility and the IWM
        // drive-disable delay in crystal time (the 2026-10-25 bug this file
        // was written for). Exiting 0 made all of it a silent pass, and the
        // lowercase word was invisible to tools/check_ctest_skips.sh, whose
        // detector matched `^SKIP` only (widened 2026-11-01).
        // roms/apple2cp.rom is in tools/test_media.sha256, so CI never skips.
        std::printf("SKIP iicplus_accelerator: needs roms/apple2cp.rom\n");
        return 77;
    }

    EmulationController c;
    c.setCyclesPerFrame(POM2_TIMING_NTSC.cyclesPerFrame);
    c.setVideoStandard(VideoStandard::NTSC);
    {
        auto st = c.lockState();
        st.memory().setIIEMode(true);
        expect(st.memory().loadAppleIIRom(rom.c_str(), /*pickLower16KFor32K=*/true),
               "the //c Plus ROM loads");
        st.cpu().setCpuMode(M6502::CpuMode::CMOS);
        st.memory().resetSoftSwitches();
    }
    {
        std::lock_guard<pom2::StateMutex> lk(c.stateMutex());
        c.installSocketAccelerator();
    }
    pom2::ZipChip& zip = c.iicPlusAccelerator();
    {
        auto st = c.lockState();
        expect(st.memory().isIIcPlus(), "the ROM is a //c Plus");
        // [B] Apple IIc Technical Reference, 2nd ed.: "The Apple IIc Plus has
        // no 80/40-column switch", and $C060 is "reserved" there. A setting a
        // //c left in the 40 position must not reach this machine's bus.
        st.memory().setIic40ColumnSwitch(true);
        expect((st.memory().memRead(0xC060) & 0x80) == 0,
               "$C060 bit 7 stays clear: a //c Plus has no 80/40 switch");
        st.memory().setIic40ColumnSwitch(false);
        expect(st.memory().cpuSocketAccelerator() == &zip,
               "the //c Plus seats its own accelerator, not the user's Zip Chip");
    }
    c.setMode(EmulationController::Mode::Running);

    // Power-on: the ROM unlocks, sets it fast, programs the slot mask and
    // locks it again.
    c.hardReset();
    runFrames(c, 120);
    expect(zip.fast(), "after a reset the ROM leaves the accelerator fast");
    expect(!zip.unlocked(), "…and locked");
    {
        auto st = c.lockState();
        const double m = st.memory().cpuSpeedMultiplier();
        std::printf("  //c Plus after reset: fast=%d multiplier=%.2f slot mask=$%02X\n",
                    zip.fast(), m, zip.slotSpeakerMask());
        expect(zip.delayActive(st.memory().getCycleCounter()) ||
               std::fabs(m - pom2::ZipChip::kFastHz / 1022727.0) < 0.01,
               "the frame loop runs it at 4 MHz");
    }
    expect(c.getCyclesPerFrame() == POM2_TIMING_NTSC.cyclesPerFrame, "the budget is 1x — the 4x is the chip's");

    // Code that touches no slot or speaker runs at the full 4 MHz once the
    // ROM's own disk polling has stopped opening 52 ms slow windows.
    {
        auto st = c.lockState();
        st.memory().memWrite(0x0300, 0x4C);   // JMP $0300
        st.memory().memWrite(0x0301, 0x00);
        st.memory().memWrite(0x0302, 0x03);
        st.cpu().setProgramCounter(0x0300);
    }
    runFrames(c, 10);
    {
        auto st = c.lockState();
        const double m = st.memory().cpuSpeedMultiplier();
        std::printf("  idle loop: multiplier=%.2f\n", m);
        expect(std::fabs(m - pom2::ZipChip::kFastHz / 1022727.0) < 0.01,
               "an idle loop runs at 4 MHz");
    }

    // Esc held through the reset: the key and its strobe survive the reset
    // line, the ROM reads $9B after its delay and slows the accelerator.
    {
        auto st = c.lockState();
        st.memory().queueKey(0x9B);
    }
    c.hardReset();
    runFrames(c, 120);
    expect(!zip.fast(), "Esc held at reset puts the //c Plus at 1 MHz");
    {
        auto st = c.lockState();
        const double m = st.memory().cpuSpeedMultiplier();
        std::printf("  with Esc: fast=%d multiplier=%.2f\n", zip.fast(), m);
        expect(std::fabs(m - 1.0) < 1e-9, "…and the frame loop runs at 1x");
    }

    // A reset without Esc goes back to 4 MHz.
    {
        auto st = c.lockState();
        (void)st.memory().memRead(0xC010);   // the key is gone
        st.memory().queueKey(0x8D);          // something else in the latch
        (void)st.memory().memRead(0xC010);
    }
    c.hardReset();
    runFrames(c, 120);
    expect(zip.fast(), "a reset without Esc is back at 4 MHz");

    // Esc held through the POWER switch: the latch is cleared at power-on,
    // but the keyboard encoder's first scan finds the key still down and
    // strobes it, so the ROM slows the accelerator as on Ctrl-Reset.
    constexpr uint16_t kEscToken = 256;      // GLFW_KEY_ESCAPE
    {
        auto st = c.lockState();
        st.memory().setKeyHeld(kEscToken, true);
        st.memory().queueKey(0x9B);
    }
    c.coldBoot();
    runFrames(c, 120);
    expect(!zip.fast(), "Esc held at power-on puts the //c Plus at 1 MHz");
    {
        auto st = c.lockState();
        (void)st.memory().memRead(0xC010);
        st.memory().setKeyHeld(kEscToken, false);
        st.memory().queueKey(0x9B);          // typed and released: latched only
    }
    c.coldBoot();
    runFrames(c, 120);
    expect(zip.fast(), "a key released before power-on is not seen: 4 MHz");

    // A //c Plus snapshot from before 2026-10-21 carries the user's //e Zip
    // (boot-fast byte 0 when that option booted slow). It is not this
    // chip's state: the restore takes the reset state, 4 MHz.
    {
        pom2::ZipChip socketZip;
        socketZip.setBootFast(false);
        socketZip.onReset(0);
        std::vector<uint8_t> blob;
        socketZip.appendSnapshotState(blob);
        expect(zip.loadSnapshotState(blob.data(), blob.size()), "the old blob is accepted");
        expect(zip.fast() && !zip.unlocked(), "…and leaves the //c Plus chip fast and locked");
        std::vector<uint8_t> own;
        zip.ioWrite(0x5B, 0x00, 0);          // locked: ignored, still fast
        zip.appendSnapshotState(own);
        pom2::ZipChip copy;
        copy.setSoldered(true);
        expect(copy.loadSnapshotState(own.data(), own.size()) && copy.fast(),
               "the chip's own blob round-trips");
    }

    // The IWM's drive-disable delay (8388608 ticks of the 7M crystal,
    // ~1.17 s) is crystal time. Under the 4 MHz it was counted in CPU
    // cycles and the drive went idle after ~0.3 s once the slot-6 slow
    // window had lapsed (bug hunt 2026-10-25). A chip left fast, no slow
    // window: the delay must last its stock length in CPU cycles x 3.9.
    {
        pom2::ZipChip fastZip;               // fast, slowUntil = 0
        constexpr uint64_t kDelayStock = (8388608ull * 1022727ull) / 7159090ull;
        const uint64_t kDelayFast = static_cast<uint64_t>(
            static_cast<double>(kDelayStock) * (pom2::ZipChip::kFastHz / 1022727.0));
        auto spinDown = [&](bool stockTime) {
            pom2::IWMDevice iwm;
            if (stockTime)
                iwm.setStockSpan([&](uint64_t a, uint64_t b) {
                    return fastZip.stockCyclesBetween(a, b);
                });
            iwm.tick(1000);
            iwm.write(0x09, 0);              // motor on
            iwm.tick(1002);
            iwm.write(0x08, 0);              // motor off → MODE_DELAY
            const bool armed = !iwm.isIdle();
            iwm.tick(1002 + kDelayStock + 100);
            const bool idleAtStock = iwm.isIdle();
            iwm.tick(1002 + kDelayFast + 100);
            return std::array<bool, 3>{ armed, idleAtStock, iwm.isIdle() };
        };
        const auto cpuTime = spinDown(false);
        expect(cpuTime[0] && cpuTime[1], "control: without the stock span the delay is CPU cycles");
        const auto crystal = spinDown(true);
        expect(crystal[0] && !crystal[1],
               "under the 4 MHz the IWM drive-disable delay ran out in CPU time");
        expect(crystal[2], "…and it must still end, at its crystal length");
        // The span itself: 1x inside the slow window, 4 MHz past it.
        fastZip.ioRead(0xEC, 0, 0, 0);          // a slot-6 access: 52 ms slow
        const uint64_t slowEnd = static_cast<uint64_t>(1022727.0 * 0.052);
        const uint64_t s = fastZip.stockCyclesBetween(0, slowEnd + 4000);
        expect(s + 2 >= slowEnd + 1000 && s <= slowEnd + 1024,
               "stockCyclesBetween: the slow window counts 1x, the rest at 4 MHz");
    }

    // BELOW the stock clock: the //c Plus's chip set to $84 (0.6667 MHz,
    // [B] ZIP CHIP manual Table 3 p. 23), its slot mask cleared so no slow
    // window ever opens. The IWM keeps the crystal's time, so its clock moves
    // stock/0.6667 MHz = 1.534 cycles per CPU cycle. Until 2026-12-22 only a
    // CPU above stock was converted and the IWM ran at the CPU's rate (1.0
    // per cycle): its 1 s drive-disable delay lasted 1.5 s.
    {
        auto st = c.lockState();
        const uint8_t prog[] = {
            0x78,                               // SEI
            0xA9, 0x5A,                         // LDA #$5A
            0x8D, 0x5A, 0xC0, 0x8D, 0x5A, 0xC0, // STA $C05A x4: unlock
            0x8D, 0x5A, 0xC0, 0x8D, 0x5A, 0xC0,
            0xA9, 0x00, 0x8D, 0x5C, 0xC0,       // $C05C = 0: no slot, no speaker
            0xA9, 0x84, 0x8D, 0x5D, 0xC0,       // $C05D = $84: 0.6667 MHz
            0xA9, 0xA5, 0x8D, 0x5A, 0xC0,       // lock
            0x4C, 0x1E, 0x03,                   // JMP $031E (here)
        };
        for (std::size_t i = 0; i < sizeof prog; ++i)
            st.memory().memWrite(static_cast<uint16_t>(0x0300 + i), prog[i]);
        st.cpu().setProgramCounter(0x0300);
    }
    runFrames(c, 10);   // the program runs; any window the ROM left lapses
    uint64_t cpu0 = 0, iwm0 = 0;
    {
        auto st = c.lockState();
        expect(zip.speedRegister() == 0x84 && zip.slotSpeakerMask() == 0x00,
               "the program set $C05D = $84 and cleared the slot mask");
        const double m = st.memory().cpuSpeedMultiplier();
        std::printf("  $C05D = $84: multiplier=%.4f\n", m);
        expect(std::fabs(m - pom2::ZipChip::speedHzFor(0x84) / 1022727.0) < 1e-9,
               "the frame loop runs it at 0.6667 MHz");
        cpu0 = st.memory().getCycleCounter();
        c.iwm().tick(cpu0);                     // the IWM at this very cycle
        iwm0 = c.iwm().emuCycles();
    }
    runFrames(c, 60);
    {
        auto st = c.lockState();
        const uint64_t cpu1 = st.memory().getCycleCounter();
        c.iwm().tick(cpu1);
        const double cpuSpan = static_cast<double>(cpu1 - cpu0);
        const double iwmSpan = static_cast<double>(c.iwm().emuCycles() - iwm0);
        const double want = cpuSpan * 1022727.0 / pom2::ZipChip::speedHzFor(0x84);
        std::printf("  below stock: %.0f CPU cycles -> %.0f IWM cycles (want %.0f)\n",
                    cpuSpan, iwmSpan, want);
        // 0.1 %: each tick truncates its span to whole cycles (IWMDevice.h,
        // setStockSpan), a tick per 4096-cycle grid point, about 200 here.
        expect(cpuSpan > 600000.0, "60 frames at 0.6667 MHz ran");
        expect(std::fabs(iwmSpan - want) <= want * 0.001,
               "below stock the IWM's clock is the crystal's, not the CPU's");
    }

    // The same on a Liron card's private IWM, which converts by the clock the
    // card is told (setMachineCpuClock) rather than through Memory.
    if (pom2::findResource("roms/liron.rom").empty()) {
        std::printf("SKIP Liron half: needs roms/liron.rom\n");
    } else {
        pom2::LironCard liron(5);
        liron.setStandardClock(1022727.0);
        const double slowHz = pom2::ZipChip::speedHzFor(0x84);
        liron.setCpuClock(slowHz);
        liron.setMachineCpuClock(slowHz);
        liron.advanceCycles(1000);              // the first tick anchors
        const uint64_t before = liron.iwm().emuCycles();
        liron.advanceCycles(100000);
        const uint64_t delta = liron.iwm().emuCycles() - before;
        const uint64_t want = static_cast<uint64_t>(100000.0 * 1022727.0 / slowHz);
        std::printf("  Liron below stock: 100000 CPU cycles -> %llu IWM cycles (want %llu)\n",
                    static_cast<unsigned long long>(delta), static_cast<unsigned long long>(want));
        expect(delta + 1 >= want && delta <= want, "a Liron's IWM keeps crystal time below stock");
        // Equal clocks: exactly 1:1, no rounding.
        pom2::LironCard plain(5);
        plain.setStandardClock(1022727.0);
        plain.setCpuClock(1022727.0);
        plain.setMachineCpuClock(1022727.0);
        plain.advanceCycles(1000);
        plain.advanceCycles(12345);
        expect(plain.iwm().emuCycles() == 13345, "a Liron at the stock clock: the CPU's count");
    }

    c.setMode(EmulationController::Mode::Stopped);
    if (failures) return 1;
    std::printf("OK iicplus_accelerator\n");
    return 0;
}
