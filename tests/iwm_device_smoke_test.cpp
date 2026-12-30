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

// Smoke test for IWMDevice — the MAME-faithful port at IWMDevice.{h,cpp}.
// Verifies the surface that's directly exercised by the Apple //c+ alt
// firmware cold-reset path:
//   1. Reset state matches MAME `iwm.cpp:59-81 @ mame0289`.
//   2. Mode register handshake via $C0nF write + $C0nE read returns
//      the mode low-5-bits in the status register (MAME `iwm.cpp:299 @ mame0289`).
//   3. Write-handshake register reads $0xBF (bit 7 ready, bit 6 clear)
//      from a fresh cold reset (MAME `iwm.cpp:69 @ mame0289`).
//   4. control_ tracks Q6/Q7/motor/drive-select bits via even/odd
//      offset decode (MAME `iwm.cpp:177-188 @ mame0289`).
//   5. Sync state machine is callable as a no-op when inactive (MAME
//      `iwm.cpp:389-390 @ mame0289 sync` returns immediately when !m_active).
//
// The bit-shift transitions (SR_/SW_ states) are not exercised here —
// they need a real flux source from DiskImage and would belong in a
// dedicated flux-replay smoke test.

#include "TestTempPath.h"
#include "Disk35Image.h"
#include "IWMDevice.h"
#include "Sony35Drive.h"
#include "Woz35Fixture.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using pom2::IWMDevice;

void testResetState()
{
    IWMDevice iwm;
    assert(iwm.mode()    == 0x00);
    assert(iwm.status()  == 0x00);
    assert(iwm.whd()     == 0xBF);
    assert(iwm.control() == 0x00);
    assert(iwm.data()    == 0x00);
    std::printf("  ok: cold reset state matches MAME iwm.cpp:59-81 @ mame0289\n");
}

void testControlBits()
{
    IWMDevice iwm;
    // Offsets 8..15 toggle control bits 0..7 (even=clear, odd=set).
    iwm.write(0x9, 0);              // set bit 4 (motor enable)
    assert((iwm.control() & 0x10) != 0);
    iwm.write(0xB, 0);              // set bit 5 (drive 2 select)
    assert((iwm.control() & 0x20) != 0);
    iwm.write(0xD, 0);              // set bit 6 (Q6)
    assert((iwm.control() & 0x40) != 0);
    iwm.write(0xF, 0);              // set bit 7 (Q7)
    assert((iwm.control() & 0x80) != 0);
    iwm.write(0x8, 0);              // clear bit 4
    assert((iwm.control() & 0x10) == 0);
    std::printf("  ok: control register bit decode (MAME iwm.cpp:177-188 @ mame0289)\n");
}

void testModeStatusEcho()
{
    IWMDevice iwm;
    // Step 1: motor on so write_mode_w fires when offset & 1.
    // Without active state the write goes through mode_w (inactive
    // path) — that's exactly what the //c+ alt firmware does at
    // $C0EF when probing the IWM (before any drive is engaged).
    iwm.write(0xD, 0);              // Q6 set
    iwm.write(0xF, 0x1F);           // mode_w(0x1F) — control 0xC0 + odd
    // Low 5 of status reflects low 5 of mode (MAME line 259).
    assert((iwm.status() & 0x1F) == 0x1F);
    // Read $C0nE with Q6 high → control 0x40 → returns status.
    // The IWM read also pre-runs control() which clears Q7 (offset 0xE
    // is even, low 4 bit = bit 7 of control → 0). Status low 5 must
    // still be the mode echo.
    const uint8_t v = iwm.read(0xE);
    assert((v & 0x1F) == 0x1F);
    // WPT bit 7 high (no disk loaded → write-protected by default in
    // POM2 IWM read).
    assert((v & 0x80) != 0);
    std::printf("  ok: mode_w → status echo via $C0nF / $C0nE (MAME iwm.cpp:287-309 @ mame0289)\n");
}

void testWhdReadIdle()
{
    IWMDevice iwm;
    // Read $C0nC with Q7 high + Q6 low → control 0x80 → returns whd.
    // Cold value is 0xBF; the //c+ alt firmware leans on bit 7 = 1
    // ("ready") to make its boot-time IWM init proceed.
    iwm.write(0xF, 0);              // Q7 set (write mode)
    iwm.write(0xC, 0);              // Q6 clear (this read clears Q6)
    const uint8_t v = iwm.read(0xC);
    assert(v == 0xBF);
    std::printf("  ok: whd cold read = 0xBF (MAME iwm.cpp:69 @ mame0289 / read case 0x80)\n");
}

void testSyncNoCrashWhenInactive()
{
    IWMDevice iwm;
    // sync() must early-return when m_active is IDLE (MAME line 337-338).
    // No disk attached → still safe.
    iwm.tick(1'000'000);
    iwm.sync(1'000'000);
    iwm.tick(2'000'000);
    iwm.sync(2'000'000);
    // No assertion needed — we're checking that the call doesn't
    // segfault, divide by zero, or otherwise mis-step.
    std::printf("  ok: sync() inactive path is safe\n");
}

void testDataWLatchedMode()
{
    // SYNCHRONOUS modes only: whether a store clears WHD bit 7 there is [F],
    // undocumented; POM2 follows [D] MAME iwm.cpp:311-318 @ mame0289, latch
    // bit set only. Asynchronous modes clear it whatever the latch bit says:
    // testAsyncHandshakeWithoutLatch. Two fresh IWMs, so the cold value
    // (0xBF, bit 7 = 1) starts each branch.

    // --- Non-latched path (mode bit 0 = 0): whd bit 7 must survive. ---
    {
        IWMDevice iwm;
        // Mode_w fires when control 0xC0 + odd offset write while !active.
        iwm.write(0xD, 0);      // Q6 set
        iwm.write(0xF, 0x00);   // mode_w(0x00) — non-latched + sync
        // Engage write mode: motor on (active) then Q7 (write).
        iwm.write(0x9, 0);      // motor on → MODE_ACTIVE
        // whd cold value 0xBF has bit 7 set. Entering MODE_WRITE sets
        // bit 6 on top → whd = 0xFF. Verify bit 7 is still up before
        // the data write so the assertion below is meaningful.
        iwm.write(0xF, 0);      // Q7 set → MODE_WRITE (this is also a
                                // mode_w call site if !active — but we
                                // are active, so it falls to data_w
                                // path. Even offset → no dispatch.)
        // Actually offset 0xF is odd. With (control & 0xC0) == 0xC0
        // (Q7+Q6 both set) and we're active, this fires data_w(0).
        // That's fine — non-latched, so whd bit 7 survives.
        assert((iwm.whd() & 0x80) != 0);
        // Explicit data_w(0xBB) via $C0EF write.
        iwm.write(0xF, 0xBB);
        assert((iwm.whd() & 0x80) != 0);   // non-latched: bit 7 sticks
        assert(iwm.data() == 0xBB);
    }

    // --- Latched path (mode bit 0 = 1): whd bit 7 must clear. ---
    {
        IWMDevice iwm;
        iwm.write(0xD, 0);      // Q6 set
        iwm.write(0xF, 0x01);   // mode_w(0x01) — latched + sync
        iwm.write(0x9, 0);      // motor on → MODE_ACTIVE
        iwm.write(0xF, 0);      // Q7 set → MODE_WRITE (also fires
                                // data_w(0) because we're active +
                                // control 0xC0 + odd offset). In
                                // latched mode this clears whd bit 7
                                // immediately.
        assert((iwm.whd() & 0x80) == 0);
        iwm.write(0xF, 0xAA);   // data_w(0xAA) — sanity
        assert((iwm.whd() & 0x80) == 0);
        assert(iwm.data() == 0xAA);
    }

    std::printf("  ok: synchronous data_w handshake follows the latch bit (MAME iwm.cpp:311-318 @ mame0289)\n");
}

void testDevselFiresOnReset()
{
    // MAME `iwm.cpp:79 @ mame0289` fires `m_devsel_cb(0)` once during device_reset.
    // POM2 mirrors via `fireDevsel(0)` — but only if devsel_ was
    // non-zero (else idempotent). Test that the callback fires when
    // we install it before reset and the IWM had a non-zero devsel
    // from a prior session.
    IWMDevice iwm;
    int fires = 0;
    uint8_t lastValue = 0xFF;
    iwm.setDevselCallback([&](uint8_t v) { ++fires; lastValue = v; });
    // Set up an active drive selection: motor on with SEL=1 → devsel=2.
    iwm.write(0xB, 0);      // SEL set
    iwm.write(0x9, 0);      // motor on → devsel = 2
    assert(fires >= 1);
    assert(lastValue == 2);
    const int firesBeforeReset = fires;
    iwm.reset();
    // The reset must have notified the host that devsel went back to 0.
    assert(fires > firesBeforeReset);
    assert(lastValue == 0);
    std::printf("  ok: devsel callback fires on reset (MAME iwm.cpp:79 @ mame0289)\n");
}

#include "Memory.h"

void testMemoryMirror()
{
    // Memory's $C0E0-$C0EF mirror only fires on `iicHasAltBank` (//c
    // 32K or //c+ profile). Build a synthetic 32K ROM with a valid
    // reset vector so `loadAppleIIRom(pickLower=true)` flips
    // iicHasAltBank = true, then verify that writes to $C0EF reach
    // the IWM mode register.
    Memory mem;
    IWMDevice iwm;
    mem.setIWM(&iwm);
    mem.setIIEMode(true);

    // Minimal 32K //c+-style image: reset vector at $FFFC = $FA62, plus
    // the MAME `apple2e.cpp:1275-1299` probe bytes — byte at offset
    // 0x3bc0 must be 0x00 (= //c-class) AND byte at 0x3bbf must be 0x05
    // (= //c+). Without the //c+ probe Memory keeps `isIIcPlus=false`
    // and never dispatches $C0E0-$C0EF to the IWM (Theme 6 D-2-1 fix).
    namespace fs = std::filesystem;
    std::vector<uint8_t> rom(32 * 1024, 0);
    rom[0x3BBF] = 0x05;  // //c+ marker (//c-class probe at 0x3BC0 is implicit 0)
    rom[0x3FFC] = 0x62; rom[0x3FFD] = 0xFA;
    rom[0x7FFC] = 0x88; rom[0x7FFD] = 0xC7;
    const fs::path tmp = pom2test::tempDir() /
                         "pom2_iwm_mirror_smoke.rom";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(rom.data()),
                static_cast<std::streamsize>(rom.size()));
    }
    assert(mem.loadAppleIIRom(tmp.string().c_str(), /*pickLower=*/true));
    fs::remove(tmp);

    // Simulate the //c+ alt firmware's IWM mode probe:
    //   1. set Q6 (read $C0ED)
    //   2. write mode register: STA $C0EF, value = $1F
    //   3. read status via $C0EE — low 5 bits should echo $1F
    (void)mem.memRead(0xC0ED);              // Q6 on, loadMode tracking in IWM
    mem.memWrite(0xC0EF, 0x1F);             // mode_w(0x1F)
    const uint8_t status = mem.memRead(0xC0EE);
    // The Memory mirror only runs the IWM in shadow — the value
    // returned to the CPU is still from the slot bus, which has no
    // DiskII in this minimal harness, so `status` here is the slot
    // bus's "no card" floating-bus value (0x00). But the IWM should
    // have seen the mode write — inspect via the getter.
    (void)status;
    assert((iwm.mode() & 0x1F) == 0x1F);
    assert((iwm.status() & 0x1F) == 0x1F);
    std::printf("  ok: Memory $C0E0-$C0EF mirror reaches IWMDevice on //c+ profile\n");
}

// ─── The bit-cell window table (MAME iwm.cpp:335-361 @ mame0289) ────────────────────
// All four mode-bit-4-3 rows, both halves. Apple's //c-class firmware only
// ever selects 0x00 and 0x08, which is how `case 0x18` sat at 18 (upstream:
// 16) with every test and every disk in the corpus green. Row 0x10 is the
// spec's 32, not MAME's 36: [B] IWM spec rev 19 p. 4 (page image), "slow 8M"
// windows 8-23 / 24-39 / 40-55 periods of FCLK/2, and p. 2 "in 8M and slow
// mode the cell time will be 32 periods"; [D] MAME iwm.cpp:357 @ mame0289
// reads 36. The UniDisk 3.5's own IWM selects it (mode $17).
void testWindowSizeTable()
{
    struct Row { uint8_t mode; uint64_t window; uint64_t half; };
    static const Row rows[] = {
        { 0x00, 28, 14 },
        { 0x08, 14,  7 },
        { 0x10, 32, 16 },
        { 0x18, 16,  8 },
    };
    for (const Row& row : rows) {
        IWMDevice iwm;
        // mode_w: write $C0nF with Q6 already high (MAME iwm.cpp:287-293 @ mame0289).
        iwm.write(0xD, 0);                 // Q6 set
        iwm.write(0xF, row.mode);
        assert((iwm.mode() & 0x18) == row.mode);
        if (iwm.windowSize() != row.window ||
            iwm.halfWindowSize() != row.half) {
            std::fprintf(stderr,
                "FAIL: mode $%02X window %llu/%llu, expected %llu/%llu\n",
                row.mode,
                static_cast<unsigned long long>(iwm.windowSize()),
                static_cast<unsigned long long>(iwm.halfWindowSize()),
                static_cast<unsigned long long>(row.window),
                static_cast<unsigned long long>(row.half));
            std::abort();
        }
    }
    std::printf("  ok: window/half-window table (MAME's, row 0x10 the spec's)\n");
}

// ─── Asynchronous mode: the data register clears after a DATA READ only ───
// [B] IWM spec rev 19 p. 3 (page image): "will be cleared 14 FCLK periods
// (about 2 uS) after a valid data read takes place". [D] MAME iwm.cpp:284-285
// @ mame0289 armed the clear on any access with Q7 low, so a phase-line
// access or a status read threw away a byte nobody had read.
void testAsyncClearOnlyAfterDataRead()
{
    IWMDevice iwm;   // no drive: the noise path still shifts bytes in
    iwm.write(0xD, 0);
    iwm.write(0xF, 0x0B);            // latch, async, fast — written while idle
    iwm.write(0xC, 0);
    iwm.write(0xE, 0);               // Q6 = Q7 = 0: read the data register
    uint64_t c = 10;
    iwm.tick(c);
    iwm.write(0x9, 0);               // enable
    while (!(iwm.data() & 0x80) && c < 200000) iwm.tick(++c);
    assert((iwm.data() & 0x80) && "the noise path latched no byte");
    iwm.write(0x0, 0);               // CA0 off: not a read
    iwm.tick(c + 3);                 // 21 ticks > 14
    assert((iwm.data() & 0x80) && "a phase-line access cleared the async data latch");
    // An odd read of the same register drives nothing (pp. 5, 7: A0 is /READ),
    // so it is no data read either.
    (void)iwm.read(0x9);
    iwm.tick(c + 6);
    assert((iwm.data() & 0x80) && "an odd read cleared the async data latch");
    const uint8_t v = iwm.read(0xC); // a valid data read
    assert(v & 0x80);
    iwm.tick(c + 9);
    assert(iwm.data() == 0 && "a data read did not clear the async latch 14 FCLK later");
    std::printf("  ok: async data latch clears 14 FCLK after a data read only\n");
}

// ─── Asynchronous write: the first load, half a cell in ───────────────────
// [B] IWM spec rev 19 p. 2 (page image): "In asynchronous mode the write shift
// register is loaded every 8 bit cell times starting seven CLK periods after
// the write state begins"; CLK is FCLK in fast mode and FCLK / 2 in slow mode.
// The load empties the latched buffer (WHD bit 7 set): 7 FCLK ticks after the
// write state begins in fast mode, 14 in slow. [B] Bailey (Apple), IWM notes, 29
// Nov 1983, sheet 2 (page image): "Eight +/- 1/2 FCLOCKS after set L7".
// [D] MAME iwm.cpp:483 @ mame0289 waits 7 in both.
void testAsyncWriteLoadDelay()
{
    struct Row { uint8_t mode; uint64_t ticks; };
    static const Row rows[] = { { 0x0B, 7 }, { 0x03, 14 } };   // latch+async, fast / slow
    for (const Row& row : rows) {
        IWMDevice iwm;
        iwm.write(0xD, 0);               // Q6 = 1
        iwm.write(0xF, row.mode);        // mode register, written while idle
        iwm.write(0xE, 0);               // Q7 = 0
        iwm.write(0xC, 0);               // Q6 = 0
        const uint64_t c0 = 100;
        iwm.tick(c0);
        iwm.write(0x9, 0);               // enable: read mode
        iwm.write(0xD, 0);               // Q6 = 1
        iwm.write(0xF, 0x96);            // Q7 = 1: the write state begins, buffer full
        assert(!(iwm.whd() & 0x80) && "latched mode: the data write fills the buffer");
        // One CPU cycle is seven ticks (CpuClock.h).
        iwm.tick(c0 + row.ticks / 7 - 1);
        const bool early = (iwm.whd() & 0x80) != 0;
        iwm.tick(c0 + row.ticks / 7);
        const bool onTime = (iwm.whd() & 0x80) != 0;
        if (early || !onTime) {
            std::fprintf(stderr,
                "FAIL: mode $%02X: the first async load must land %llu ticks "
                "after the write state begins (%s)\n", row.mode,
                static_cast<unsigned long long>(row.ticks),
                early ? "it came early" : "it never came");
            std::abort();
        }
    }
    std::printf("  ok: async write loads 7 CLK after the write state begins (14 ticks slow)\n");
}

// ─── Asynchronous write: the bit cells after the load ─────────────────────
// [B] Bailey, 29 Nov 1983, sheet 2 (page image): the first load ends eight
// periods after L7 is set, "After 8 more FCLOCKS the MSB of the byte to be
// written (which is 1) will cause the WRDATA output to toggle", and each later
// load ends eight cells after the last. So the first flux is a whole cell after
// the write state begins, and the cells of two bytes run on evenly. [A] A real
// Liron, mode $07: 3.95 us, 28 FCLK, from /WRREQ to the first WRDATA edge
// (robertrico/a2m2053_controller @ 9eb1d0f, docs/captures/m6/
// 2026-10-12_pr5_packet-start_20us.png). [D] MAME has half of that.
void testAsyncWriteCellSpacing()
{
    struct Row { uint8_t mode; uint64_t half; };
    static const Row rows[] = { { 0x03, 14 }, { 0x0B, 7 }, { 0x13, 16 }, { 0x1B, 8 } };
    for (const Row& row : rows) {
        IWMDevice iwm;
        iwm.write(0xD, 0);
        iwm.write(0xF, row.mode);
        iwm.write(0xE, 0);
        iwm.write(0xC, 0);
        const uint64_t c0 = 100;
        iwm.tick(c0);
        iwm.write(0x9, 0);
        iwm.write(0xD, 0);
        iwm.write(0xF, 0xFF);            // the write state begins, first byte in
        iwm.tick(c0 + 4);
        assert((iwm.whd() & 0x80) && "the first byte is loaded by then");
        iwm.write(0xF, 0xFF);            // the second byte
        iwm.tick(c0 + 32 * row.half / 7 + 1);   // past the sixteenth flux, before the underrun
        std::vector<uint8_t> blob;
        iwm.appendSnapshotState(blob);
        auto get = [&](size_t at, int bytes) {
            uint64_t v = 0;
            for (int i = 0; i < bytes; ++i) v |= uint64_t(blob[at + size_t(i)]) << (8 * i);
            return v;
        };
        // Magic, eight 64-bit stamps, the flux count, the fluxes.
        const uint64_t count = get(68, 4);
        bool ok = count == 16;
        for (uint64_t i = 0; ok && i < count; ++i)
            ok = get(72 + size_t(i) * 8, 8) == c0 * 7 + row.half * (2 + 2 * i);
        if (!ok) {
            std::fprintf(stderr, "FAIL: mode $%02X: %llu fluxes, first at +%lld ticks, expected "
                "16 from +%llu every %llu\n", row.mode, static_cast<unsigned long long>(count),
                static_cast<long long>(count ? get(72, 8) - c0 * 7 : 0),
                static_cast<unsigned long long>(2 * row.half),
                static_cast<unsigned long long>(2 * row.half));
            std::abort();
        }
    }
    std::printf("  ok: async write cells are evenly spaced across a load, slow and fast\n");
}

namespace {
uint64_t blobGet(const std::vector<uint8_t>& blob, size_t at, int bytes)
{
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= uint64_t(blob[at + size_t(i)]) << (8 * i);
    return v;
}
void blobPut(std::vector<uint8_t>& blob, size_t at, int bytes, uint64_t v)
{
    for (int i = 0; i < bytes; ++i) blob[at + size_t(i)] = uint8_t(v >> (8 * i));
}
void setMode(IWMDevice& iwm, uint8_t mode)   // while idle; leaves Q6 = Q7 = 0
{
    iwm.write(0xD, 0);
    iwm.write(0xF, mode);
    iwm.write(0xE, 0);
    iwm.write(0xC, 0);
}
}  // namespace

// ─── The asynchronous handshake does not need the latch bit ───────────────
// [B] Bailey, 29 Nov 1983, sheet 2 (page image): the handshake bit is "set by
// the end of the parallel load and reset by the write data command"; US patent
// 4,742,448 col. 10: the same. No latch condition in either. [D] MAME
// iwm.cpp:311-318 @ mame0289 has one, and underruns at the first load.
void testAsyncHandshakeWithoutLatch()
{
    for (const uint8_t mode : { uint8_t(0x0E), uint8_t(0x0A) }) {
        IWMDevice iwm;
        setMode(iwm, mode);
        iwm.tick(100);
        iwm.write(0x9, 0);
        iwm.write(0xD, 0);
        iwm.write(0xF, 0xFF);
        assert(!(iwm.whd() & 0x80) && "an async store must reset the handshake bit");
        iwm.tick(110);                   // 70 ticks: loaded, five cells in
        assert((iwm.whd() & 0xC0) == 0xC0 && "loaded, and no underrun");
        std::vector<uint8_t> blob;
        iwm.appendSnapshotState(blob);
        assert(blobGet(blob, 68, 4) == 5 && "the byte's fluxes are written");
    }
    std::printf("  ok: async handshake works with the latch bit clear\n");
}

// ─── The drive-disable timer with the latch bit set ───────────────────────
// [A] UncleBernie, Applefritter #111007, rev B. Round the two measured
// FCLK counts up to the first observable bus cycle. ASYNC is independent.
void testLatchModeDisableDelay()
{
    constexpr uint64_t delays[] = {1'188'974, 581, 1'188'974, 581, 0, 0, 0, 0};
    for (uint8_t mode = 0; mode < 8; ++mode) {
        IWMDevice iwm;
        setMode(iwm, mode);
        iwm.tick(100);
        iwm.write(0x9, 0);
        iwm.tick(200);
        assert(iwm.status() & 0x20);
        iwm.write(0x8, 0);
        if (delays[mode]) {
            iwm.tick(200 + delays[mode] - 1);
            assert((iwm.status() & 0x20) && "the enable stays low while the timer runs");
            iwm.tick(200 + delays[mode]);
        }
        assert(!(iwm.status() & 0x20) && "the timer has run out");
        assert(iwm.isIdle());
    }
    std::printf("  ok: rev B drive-enable deadlines in modes 0 through 7\n");
}

// ─── L7 while the timer still holds the enable low ────────────────────────
// [B] IWM spec rev 19 p. 7 (page image): "The combination of L7 and Motor-On
// and /underrun enables /WRREQ low"; p. 8: Motor-On is "either /ENBL1 or /ENBL2
// being low", which the timer prolongs.
void testWriteStateWhileCoasting()
{
    IWMDevice iwm;
    setMode(iwm, 0x0A);                  // async, fast, one-second timer
    iwm.tick(100);
    iwm.write(0x9, 0);
    iwm.tick(200);
    iwm.write(0x8, 0);                   // motor latch off, enable still low
    iwm.tick(300);
    iwm.write(0xD, 0);
    iwm.write(0xF, 0xFF);
    iwm.tick(310);
    std::vector<uint8_t> blob;
    iwm.appendSnapshotState(blob);
    assert(blobGet(blob, 68, 4) == 5 && "a write begun while coasting writes");
    iwm.write(0xE, 0);                   // L7 clear: back to reading
    blob.clear();
    iwm.appendSnapshotState(blob);
    assert(blobGet(blob, 52, 8) == 0 && "clearing L7 ends the write");
    std::printf("  ok: L7 starts and ends a write while the drive coasts\n");
}

// ─── A 1.3.3 session caught between two bytes of a write ──────────────────
// 1.3.3 loaded each byte 7 ticks after the end of the one before and put its
// first flux half a cell less 7 ticks later. A blob saved with that load
// pending must go on with evenly spaced cells: byte A's last flux at F, byte
// B's first at F + one cell.
void testOldPendingLoadResumes()
{
    struct Row { uint8_t mode; uint64_t half; };
    static const Row rows[] = { { 0x0F, 7 }, { 0x1F, 8 }, { 0x07, 14 }, { 0x17, 16 } };
    for (const Row& row : rows) {
        IWMDevice iwm;
        setMode(iwm, row.mode);
        iwm.tick(100);
        iwm.write(0x9, 0);
        iwm.write(0xD, 0);
        iwm.write(0xF, 0xFF);
        iwm.tick(100 + 3 * row.half / 7);
        iwm.write(0xF, 0xFF);            // the second byte waits in the buffer
        iwm.tick(100 + 4 * row.half / 7);
        std::vector<uint8_t> blob;
        iwm.appendSnapshotState(blob);

        // Rewrite it as 1.3.3 left it: the last flux of byte A at F, its cell
        // ended at F + half, the load due 7 ticks after that.
        const uint64_t cycle = 1000;
        const uint64_t end = cycle * 7 - 1, flux = end - row.half;
        blobPut(blob, 4, 8, cycle);              // now_
        blobPut(blob, 20, 8, cycle * 7);         // lastSync_
        blobPut(blob, 28, 8, end + 7);           // nextStateChange_
        const size_t n = size_t(blobGet(blob, 68, 4));
        assert(n >= 1);
        for (size_t i = 0; i < n; ++i)
            blobPut(blob, 72 + 8 * i, 8, flux - 2 * row.half * (n - 1 - i));
        const size_t tail = 72 + 8 * n;          // q3, q3Active, qt, active, rw, rwState
        blobPut(blob, tail + 17, 4, 3);          // SW_WINDOW_LOAD
        blob[tail + 22] = 0x7F;                  // whd_: byte stored, no underrun
        blob[tail + 26] = 8;                     // rwBitCount_
        blob[tail + 21] = 0xFF;                  // data_
        blobPut(blob, tail + 32, 8, cycle);      // lastCpu_

        IWMDevice back;
        assert(back.loadSnapshotState(blob.data(), blob.size()));
        back.tick(cycle + 4 * row.half / 7 + 1);
        std::vector<uint8_t> out;
        back.appendSnapshotState(out);
        const uint64_t count = blobGet(out, 68, 4);
        const uint64_t next = count > n ? blobGet(out, 72 + 8 * n, 8) : 0;
        if (next != flux + 2 * row.half) {
            std::fprintf(stderr, "FAIL: mode $%02X: the resumed byte's first flux is %lld ticks "
                "after the last one, expected %llu\n", row.mode,
                static_cast<long long>(next - flux),
                static_cast<unsigned long long>(2 * row.half));
            std::abort();
        }
    }
    std::printf("  ok: a 1.3.3 blob with a pending byte resumes on the cell grid\n");
}

// ─── An odd read drives nothing, but still moves its state bit ────────────
// [B] IWM spec rev 19 p. 5 (page image): A0 is "Also the /READ input. A low on
// this input enables the IWM to send the register selected by the state onto
// the data bus". The callers answer their floating bus for an odd read
// (Memory, LironCard, IIcExternalSmartPort: `iic_onboard_smartport_smoke`).
void testOddReadDrivesNothing()
{
    for (uint8_t off = 0; off < 16; ++off)
        assert(IWMDevice::drivesBus(off) == ((off & 1) == 0));
    IWMDevice iwm;
    (void)iwm.read(0x9);               // an odd read: the enable still sets
    assert((iwm.control() & 0x10) != 0);
    (void)iwm.read(0xD);               // and Q6
    assert((iwm.control() & 0x40) != 0);
    std::printf("  ok: odd reads move their state bit and drive no data (A0 = /READ)\n");
}

// ─── A snapshot blob may not hand sync() an unwalkable timeline ───────────
//
// Fuzz finding F1 (2026-09-07). `lastSync_` and `now_` are absolute stamps on
// the same clock, restored from the file independently. With `now_` far ahead
// and `rw_` in a walking mode, `sync()`'s bit-cell walker closes the gap 14
// ticks at a time: the 104-byte blob below is ~5·10¹¹ iterations and ~1 GB of
// RSS, run from `phasesCb_` INSIDE loadSnapshotState, on the CPU worker,
// under `stateMutex` — machine and window frozen with no cancel. Reachable
// from a .pom2snap through Memory's //c+ IWM section, the Liron card blob and
// the //c external port.
//
// Two things are pinned: the blob is REJECTED (state untouched), and the
// device stays responsive afterwards. The wall-clock bound is deliberately
// enormous — the regression takes minutes to hours, so anything that finishes
// at all is the fixed behaviour.
void testSnapshotTimelineRejected()
{
    auto put64 = [](std::vector<uint8_t>& v, uint64_t x) {
        for (int i = 0; i < 8; ++i) v.push_back(uint8_t(x >> (8 * i)));
    };
    auto put32 = [](std::vector<uint8_t>& v, uint32_t x) {
        for (int i = 0; i < 4; ++i) v.push_back(uint8_t(x >> (8 * i)));
    };

    std::vector<uint8_t> blob;
    for (char c : std::string("IWM2")) blob.push_back(uint8_t(c));
    put64(blob, 0x000000FFFFFFFF00ull);   // now_      — ~1.1e12 CPU cycles
    put64(blob, 0);                       // revStart35_
    put64(blob, 0);                       // lastSync_ — the whole gap
    put64(blob, 0);                       // nextStateChange_
    put64(blob, 0);                       // syncUpdate_
    put64(blob, 0);                       // asyncUpdate_
    put64(blob, 0);                       // fluxWriteStart_
    put64(blob, 0);                       // delayDeadline_
    put32(blob, 0);                       // fluxWriteCount_
    put32(blob, 0);                       // q3Clock_
    blob.push_back(0);                    // q3ClockActive_
    put32(blob, 0);                       // qt_
    put32(blob, 1);                       // active_ = MODE_ACTIVE
    put32(blob, 4);                       // rw_     = MODE_WRITE  ← walks
    put32(blob, 0);                       // rwState_ = S_IDLE
    blob.push_back(0x00);                 // data_
    blob.push_back(0xFF);                 // whd_ — bit 6 set: the write
                                          //        walker keeps going
    blob.push_back(0x00);                 // mode_
    blob.push_back(0x20);                 // status_
    blob.push_back(0xF0);                 // control_
    blob.push_back(0x00);                 // rwBitCount_
    blob.push_back(0x00);                 // rsh_
    blob.push_back(0x00);                 // wsh_
    blob.push_back(0x02);                 // devsel_
    blob.push_back(0x0F);                 // phases_
    blob.push_back(0x00);                 // writeDataLoaded_
    assert(blob.size() == 104);

    IWMDevice iwm;
    const uint8_t modeBefore   = iwm.mode();
    const uint8_t statusBefore = iwm.status();
    const uint8_t whdBefore    = iwm.whd();

    const auto t0 = std::chrono::steady_clock::now();
    const bool loaded = iwm.loadSnapshotState(blob.data(), blob.size());
    assert(!loaded && "an implausible IWM timeline must be rejected");
    assert(iwm.mode()   == modeBefore);
    assert(iwm.status() == statusBefore);
    assert(iwm.whd()    == whdBefore);
    // Reads mutate control_/status_ by design (they ARE the soft switches),
    // so the untouched-state check above comes first; these only prove the
    // device is still responsive rather than walking the FSM for hours.
    for (uint8_t r = 0; r < 16; ++r) (void)iwm.read(r);
    const auto elapsed = std::chrono::steady_clock::now() - t0;
    assert(std::chrono::duration_cast<std::chrono::seconds>(elapsed).count() < 10
           && "loadSnapshotState + 16 reads must not walk the FSM for hours");
    std::printf("  ok: implausible snapshot timeline rejected, device untouched\n");

    // The same device, read mode, caught in a window (SR_WINDOW_EDGE_0): its
    // own times are sane, and the next access comes in after a huge gap (a
    // card whose clock ran on). The catch-up is one revolution, not all of it.
    const auto at32 = [&](size_t pos, uint32_t x) {
        for (int i = 0; i < 4; ++i) blob[pos + static_cast<size_t>(i)] = uint8_t(x >> (8 * i));
    };
    for (size_t i = 4; i < 12; ++i) blob[i] = 0;      // now_
    const size_t rw = 4 + 8 * 8 + 4 + 4 + 1 + 4 + 4;
    at32(rw, 3);                                      // MODE_READ
    at32(rw + 4, 5);                                  // SW_WINDOW_END: not a read's
    assert(!iwm.loadSnapshotState(blob.data(), blob.size()));
    at32(rw + 4, 1);                                  // SR_WINDOW_EDGE_0
    assert(iwm.loadSnapshotState(blob.data(), blob.size()));
    const auto t1 = std::chrono::steady_clock::now();
    iwm.tick(0x10);
    iwm.tick(0x0000100000000000ull);
    for (uint8_t r = 0; r < 16; ++r) (void)iwm.read(r);
    assert(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - t1).count() < 10);
    std::printf("  ok: a huge gap caught up in one revolution, whatever the state\n");
}

// The same hazard reached the honest way: a drive left MODE_IDLE for a long
// stretch (where sync() returns early and lastSync_ stops tracking) and then
// re-enabled. MAME has the same walker shape; POM2 bounds the catch-up so the
// worst case is a few milliseconds instead of unbounded.
void testSyncCatchUpIsBounded()
{
    IWMDevice iwm;
    iwm.write(0x9, 0);                 // motor on  → MODE_ACTIVE, rw = READ
    iwm.tick(1000);
    iwm.write(0x8, 0);                 // motor off → MODE_DELAY → drains idle
    iwm.tick(4'000'000);               // past the ~1.2 M-cycle disable delay
    iwm.write(0x9, 0);                 // motor back on, 500 emulated seconds on
    const auto t0 = std::chrono::steady_clock::now();
    iwm.tick(512'000'000ull);
    const auto elapsed = std::chrono::steady_clock::now() - t0;
    assert(std::chrono::duration_cast<std::chrono::seconds>(elapsed).count() < 10
           && "sync() must bound how much emulated time one call walks");
    std::printf("  ok: sync() catch-up is bounded after a long idle\n");
}

void testModeWriteDuringMotorDelay()
{
    IWMDevice iwm;
    iwm.write(0x9, 0);   // Motor enabled.
    iwm.write(0x8, 0);   // Motor disabled, still coasting.
    iwm.tick(500'000);
    assert((iwm.status() & 0x20) != 0);

    iwm.write(0xD, 0);   // Q6 = 1.
    iwm.write(0xF, 0x1C);
    assert(iwm.mode() == 0); // Active drive still decodes this as data.
    assert(iwm.data() == 0x1C);
    iwm.tick(2'000'000);
    assert((iwm.status() & 0x20) == 0);

    iwm.write(0xF, 0x1C);
    assert(iwm.mode() == 0x1C);
    assert((iwm.status() & 0x1F) == 0x1C);

    // The timer-disable bit takes the enable line high immediately the
    // next time the motor latch is cleared. The same Q6/Q7 access now
    // selects MODE without waiting for any further CPU cycles.
    iwm.write(0xE, 0);
    iwm.write(0x9, 0);
    iwm.write(0x8, 0);
    assert((iwm.status() & 0x20) == 0);
    iwm.write(0xF, 0x02);
    assert(iwm.mode() == 0x02);
}

// The IWM keeps the crystal's time in BOTH directions (tick, setStockSpan).
// Until 2026-12-22 only a CPU faster than the crystal was corrected: under a
// CPU slower than it (a Zip at $C05D = $84, 0.6667 MHz) the IWM's clock ran
// at the CPU's rate, and the 1 s drive-disable delay lasted 1.5 s.
void testCrystalTimeBelowStock()
{
    // A CPU at 2/3 of the stock clock: 1000 CPU cycles are 1500 of the crystal.
    IWMDevice slow;
    slow.setStockSpan([](uint64_t a, uint64_t b) { return (b - a) * 3 / 2; });
    slow.tick(0);
    slow.tick(1000);
    assert(slow.emuCycles() == 1500 && "1000 CPU cycles at 2/3 of stock are 1500 crystal cycles");

    // Fast then slow nets out: 2000 CPU cycles at twice stock are 1000 of the
    // crystal, taking the 500 the slow stretch had gained, then 500 more.
    double ratio = 1.5;
    IWMDevice mixed;
    mixed.setStockSpan([&](uint64_t a, uint64_t b) {
        return static_cast<uint64_t>(static_cast<double>(b - a) * ratio);
    });
    mixed.tick(0);
    mixed.tick(1000);
    assert(mixed.emuCycles() == 1500);
    ratio = 0.5;
    mixed.tick(3000);
    assert(mixed.emuCycles() == 2500 && "the crystal: 1500 + 1000");
    // Out of order, as callers tick (an access stamped inside an instruction,
    // then the frame's tick): the clock follows the CPU back, no span added.
    mixed.tick(2990);
    assert(mixed.emuCycles() == 2490);
    mixed.tick(3000);
    assert(mixed.emuCycles() == 2500);

    // The rev B drive-disable delay (Applefritter #111007) ends at its
    // crystal length: 2/3 of it in CPU cycles here, not all of it.
    constexpr uint64_t kDelayStock = 1'188'974;
    IWMDevice drive;
    drive.setStockSpan([](uint64_t a, uint64_t b) { return (b - a) * 3 / 2; });
    drive.tick(1000);
    drive.write(0x09, 0);                  // motor on
    drive.tick(1002);
    drive.write(0x08, 0);                  // motor off → MODE_DELAY
    assert(!drive.isIdle());
    drive.tick(1002 + kDelayStock * 6 / 10);
    assert(!drive.isIdle() && "0.9 of the delay in crystal time: still spinning down");
    drive.tick(1002 + kDelayStock * 2 / 3 + 100);
    assert(drive.isIdle() && "below stock the delay ends at its crystal length");

    // The lead is machine state: an optional 8-byte tail, written only while
    // non-zero, so a state with none is the older blob byte for byte.
    IWMDevice plain;
    plain.tick(0);
    plain.tick(1000);
    std::vector<uint8_t> plainBlob, slowBlob;
    plain.appendSnapshotState(plainBlob);
    slow.appendSnapshotState(slowBlob);
    assert(slowBlob.size() == plainBlob.size() + 8);
    IWMDevice back;
    assert(back.loadSnapshotState(slowBlob.data(), slowBlob.size()));
    assert(back.emuCycles() == 1500);
    back.tick(2000);                       // no stock span: 1:1 from here
    assert(back.emuCycles() == 2500 && "the restored lead carries on");
    // Without the tail it is a v1.2 blob, which loads with no lead.
    IWMDevice noTail;
    assert(noTail.loadSnapshotState(slowBlob.data(), slowBlob.size() - 8));
    // A truncated tail, or a lead beside a lag (tick() never leaves both), is refused.
    IWMDevice bad;
    assert(!bad.loadSnapshotState(slowBlob.data(), slowBlob.size() - 1));
    auto both = slowBlob;
    both[both.size() - 17] = 1;            // the lag's low byte (the v1.2 tail's second u64)
    assert(!bad.loadSnapshotState(both.data(), both.size()));
    auto zeroLead = slowBlob;
    for (std::size_t i = zeroLead.size() - 8; i < zeroLead.size(); ++i) zeroLead[i] = 0;
    assert(!bad.loadSnapshotState(zeroLead.data(), zeroLead.size()));
    assert(bad.emuCycles() == 0);
    std::printf("  ok: the IWM keeps crystal time below the stock clock too\n");
}

// The read window's edges, on a drive whose flux is written tick by tick.
// [B] IWM spec rev 19 p. 4: a 1 is 7-20 FCLK from the last edge in fast 7M,
// 01 is 21-34, 001 is 35-48; 8-23, 24-39 and 40-55 in fast 8M.
void strobe35(pom2::Sony35Drive& d, uint8_t r)
{
    d.seekPhaseW(uint8_t(r & 7)); d.seekPhaseW(uint8_t((r & 7) | 8)); d.seekPhaseW(uint8_t(r & 7));
}

void testReadWindowEdges()
{
    using namespace pom2::test;
    std::vector<std::vector<uint8_t>> tracks(160);
    std::vector<uint8_t> payload(12 * 512);
    for (int s = 0; s < 12; ++s) fillBlock(payload.data() + s * 512, s);
    tracks[0] = encodeTrack(0, 0, payload.data());
    const auto path = writeTemp("pom2-iwm-window.woz", buildWoz(tracks));
    struct Row { uint8_t mode; int apart; uint8_t byte; };
    for (const Row& row : { Row{0x0F, 7, 0xC0}, Row{0x0F, 20, 0xC0}, Row{0x0F, 21, 0xA0}, Row{0x0F, 34, 0xA0},
                            Row{0x0F, 35, 0x90}, Row{0x1F, 8, 0xC0}, Row{0x1F, 23, 0xC0}, Row{0x1F, 24, 0xA0},
                            Row{0x1F, 39, 0xA0}, Row{0x1F, 40, 0x90} }) {
        pom2::Disk35Image image;
        assert(image.loadFile(path.string()));
        image.setWriteBackEnabled(true);
        pom2::Sony35Drive drive;
        drive.setImage(&image);
        const int64_t source = image.trackPeriod125ns(0, 0);
        // Clear a stretch, then look for two places the drive puts `apart` ticks apart.
        assert(image.writeFlux125ns(0, 0, 1000, 9000, nullptr, 0, source));
        IWMDevice iwm;
        iwm.setSony35(&drive);
        iwm.write(0xD, 0); iwm.write(0xF, row.mode); iwm.write(0xE, 0); iwm.write(0xC, 0);
        iwm.write(0x9, 0);
        strobe35(drive, 2);                                  // MotorOn
        const uint64_t start = 100;
        iwm.tick(start);
        drive.revolutionAnchor(int64_t(start));
        const int64_t period = drive.ticksPerRev();
        const auto tickOf = [&](int64_t t) { return (t * period + source / 2) / source; };
        int64_t first = 4000, second = 0;
        for (; !second && first < 4200; ++first)
            for (int64_t t = first + 1; t < first + 80; ++t)
                if (tickOf(t) - tickOf(first) == row.apart) { second = t; break; }
        assert(second);
        const int64_t pair[] = { --first, second };
        assert(image.writeFlux125ns(0, 0, 3000, 8000, pair, 2, source));
        drive.notifyMediaChange();
        strobe35(drive, 2);
        const int64_t origin = drive.revolutionAnchor(int64_t(start)) * 7;
        const int64_t edge = drive.nextTransition(origin + tickOf(3500), origin);
        assert(drive.nextTransition(edge, origin) - edge == row.apart);
        uint8_t got = 0;
        // A read every four cycles, the fastest a 6502 polls: the latch clears 14
        // FCLK after one. What the track before the cleared stretch left is read out first.
        const uint64_t blank = uint64_t((origin + tickOf(3500)) / 7);
        for (uint64_t c = uint64_t((origin + tickOf(1500)) / 7); c < blank; c += 4) { iwm.tick(c); (void)iwm.read(0xC); }
        for (uint64_t c = blank; !(got & 0x80) && c < start + 4000; c += 4) {
            iwm.tick(c);
            got = iwm.read(0xC);
        }
        if (got != row.byte) {
            std::fprintf(stderr, "FAIL: mode $%02X, edges %d FCLK apart: $%02X, expected $%02X\n",
                         row.mode, row.apart, got, row.byte);
            std::abort();
        }
        image.eject();
    }
    std::printf("  ok: the read windows are the specification's, both ends included\n");
}

// An underrun ends the write at the load that found no byte ([B] IWM spec p. 3,
// US 4,742,448 col. 10), however late the next access is.
void testUnderrunStopsErasing()
{
    std::vector<uint8_t> po(819200);
    for (size_t i = 0; i < po.size(); ++i) po[i] = uint8_t(i * 7 + i / 512);
    const auto path = pom2::test::writeTemp("pom2-iwm-underrun.po", po);
    std::vector<uint8_t> first;
    for (const uint64_t wait : { 8u, 100u, 17030u }) {
        pom2::Disk35Image image;
        assert(image.loadFile(path.string()));
        image.setWriteBackEnabled(true);
        pom2::Sony35Drive drive;
        drive.setImage(&image);
        IWMDevice iwm;
        iwm.setSony35(&drive);
        iwm.tick(100);
        iwm.write(0xD, 0); iwm.write(0xF, 0x0F); iwm.write(0xE, 0); iwm.write(0xC, 0);
        iwm.write(0x9, 0);
        strobe35(drive, 2);
        drive.revolutionAnchor(100);
        const auto before = drive.debugCellStream();
        iwm.tick(5000);
        iwm.write(0xD, 0); iwm.write(0xF, 0xFF);             // one byte, no second
        iwm.tick(5000 + 17 + wait);                          // 119 ticks on, nothing to load
        assert(!(iwm.whd() & 0x40));
        iwm.write(0xE, 0);
        const auto after = drive.debugCellStream();
        assert(before.size() == after.size() && before != after);
        size_t from = 0, to = before.size() - 1;
        while (before[from] == after[from]) ++from;
        while (before[to] == after[to]) --to;
        assert(to - from < 9 && "the write went on past its last cell");
        if (first.empty()) first.assign(after.begin(), after.end());
        assert(std::equal(first.begin(), first.end(), after.begin()));
        image.eject();
    }
    std::printf("  ok: an underrun ends the write at the load, whenever it is seen\n");
}

int main()
{
    testReadWindowEdges();
    testUnderrunStopsErasing();
    testCrystalTimeBelowStock();
    testResetState();
    testWindowSizeTable();
    testAsyncClearOnlyAfterDataRead();
    testAsyncWriteLoadDelay();
    testAsyncWriteCellSpacing();
    testAsyncHandshakeWithoutLatch();
    testLatchModeDisableDelay();
    testWriteStateWhileCoasting();
    testOldPendingLoadResumes();
    testOddReadDrivesNothing();
    testSnapshotTimelineRejected();
    testSyncCatchUpIsBounded();
    testModeWriteDuringMotorDelay();
    testControlBits();
    testModeStatusEcho();
    testWhdReadIdle();
    testSyncNoCrashWhenInactive();
    testDataWLatchedMode();
    testDevselFiresOnReset();
    testMemoryMirror();
    std::printf("OK iwm_device_smoke\n");
    return 0;
}
