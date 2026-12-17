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
//   * unlocked + fast, a READ of $C058 skips the annunciator; a WRITE never
//     does;
//   * slot 6 ($C0E0) opens the 52 ms slow-down window under the reset mask;
//   * a ][+ (no iieMode) never sees the chip; reset re-locks it.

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
} // namespace

// A slot accelerator that is always fast, for the speed arbitration.
struct FastSlotStub : SlotPeripheral {
    std::string_view name() const override { return "fast slot stub"; }
    double cpuSpeedMultiplier() const override { return 3.6; }
};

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
        unlock(m);
        expect(zip.unlocked(), "four $5A writes unlock");

        expect(m.memRead(0xC058) == 0xC0, "unlocked: $C058 reads $C0");
        expect(m.memRead(0xC05C) == pom2::ZipChip::kResetSlotSpk, "unlocked: $C05C reads the mask");
        expect((m.memRead(0xC05B) & 0x13) == 0x03, "unlocked: $C05B status = fast, 64 KB cache");
        expect((m.memRead(0xC05E) & 0x01) == 0x01, "unlocked: $C05E bit 0 = LC reads ROM");
        // $C05B bit 5 is the PADDLE delay ($C05F bit 6), as the ZIP CHIP
        // manual p. 22 says; MAME read it from $C05F bit 7 (LC cache off).
        expect((m.memRead(0xC05B) & 0x20) == 0x20, "$C05B bit 5 = paddle delay on at reset ($40)");
        m.memWrite(0xC05F, 0x80);                       // LC cache off, paddle delay off
        expect((m.memRead(0xC05B) & 0x20) == 0x00, "$C05B bit 5 ignores $C05F bit 7");
        m.memWrite(0xC05F, 0x40);                       // back to the reset value
        expect((m.memRead(0xC05B) & 0x20) == 0x20, "$C05B bit 5 follows $C05F bit 6");

        // Unlocked + fast: a READ of $C059 skips the annunciator...
        (void)m.memRead(0xC059);
        expect(!m.getDisplayState().an0, "unlocked+fast: read $C059 skips AN0");
        // ...a WRITE never does (MAME calls do_io on every write; the
        // manual p. 24 says otherwise from cache — ZipChip.h, open item).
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
        // A second event RE-ARMS the window (MAME accel_temp_delay's
        // timer adjust): a PTRIG 1 ms into a slot window leaves 5 ms.
        (void)m.memRead(0xC0E0);                    // 52 ms
        m.advanceCycles(static_cast<int>(0.001 * 1022727));
        (void)m.memRead(0xC070);                    // paddles: 5 ms from now
        m.advanceCycles(static_cast<int>(0.006 * 1022727));
        expect(m.cpuSpeedMultiplier() > 3.0, "the PTRIG event re-armed the window to 5 ms");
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
                   "TransWarp + Zip, both fast: the card's 3.5x");
            uint64_t latch = m.getCycleCounter();
            m.advanceCycles(3500);
            expect(m.stockSinceCycle(latch) == 1000,
                   "both fast: stock time was divided by the Zip AND the TransWarp");
            m.memWrite(0xC074, 1);                  // the card asks for 1 MHz
            expect(card->holdsHostCpu() && m.cpuSpeedMultiplier() == 1.0,
                   "a slow TransWarp handed the machine to the Zip's 3.9x");
            latch = m.getCycleCounter();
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
        m.memWrite(0xC05A, 0x00);
    }
    c.softReset();
    expect(!zip.unlocked() && zip.fast(), "reset re-locks and boots fast");
    {
        auto st = c.lockState();
        st.memory().setIIEMode(false);              // a ][+: no Zip decode
        expect(st.memory().cpuSpeedMultiplier() == 1.0, "][+ ignores the chip");
        unlock(st.memory());
        expect(!zip.unlocked(), "][+: $C05A never reaches the chip");
    }
    c.setZipChipInstalled(false);

    // A restored slow-down deadline lies at most a second past the restored
    // counter: a hand-made state with a huge one held the machine near
    // 1 MHz until RESET (bug hunt 2026-12-09).
    {
        pom2::ZipChip chip;
        chip.onReset(0);
        std::vector<uint8_t> blob;
        chip.appendSnapshotState(blob);
        // slowUntil_ is the blob's last 8 bytes (ZipChip.cpp appendSnapshotState).
        for (std::size_t i = blob.size() - 8; i < blob.size(); ++i) blob[i] = 0xFF;
        expect(chip.loadSnapshotState(blob.data(), blob.size()), "the blob loads");
        expect(chip.delayActive(1000), "a raw restore keeps the absurd deadline");
        chip.boundRestoredDeadline(1000);
        expect(!chip.delayActive(1000), "bounded: the slow-down ends at the restored counter");
    }

    std::printf("zip_chip: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
