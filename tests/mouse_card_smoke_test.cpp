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

// MouseCard wiring smoke test: the verbatim port of MAME `bus/a2bus/mouse.cpp`
// against what the firmware relies on. Synthetic ROMs, the Apple ones being
// unbundlable; the pacing case prefers the real ones, the last two need them.
//
//   * loadRoms refuses missing files and wrong sizes.
//   * Slot ROM bank-select via PIA Port B bits 1..3, a 256-byte slice at
//     $C(s)00: MAME's `m_rom_bank = (data & 0x0e) << 7`.
//   * A pending slot IRQ (MCU PB6 driven low) survives a snapshot round trip.
//     PB6 is the card's ONLY IRQ source (MAME mouse.cpp:55 @ mame0289 +
//     `mcu_port_b_w`). Do not re-derive the line from the PIA's irqa/irqb, whose
//     MAME handlers are empty stubs: the interrupt would be lost for good, the
//     firmware rewriting PB6 only after the host services the request.
//   * MCU pacing, 0.5 MCU cycle per stock CPU cycle: `M68705P3::run` finishes
//     the instruction that straddles the budget edge, so the overshoot must be
//     billed to the next tick (MAME's `m6805_base_device::execute_run` leaves
//     `m_icount` negative and the scheduler charges the device
//     `cycles_running - m_icount`). Discarding it clocks the 68705 26-50 %
//     above its 2043600 Hz.
//   * With the real ROMs: the VBL interrupt's rate, and INITMOUSE's beam sync.
//
// Quadrature and button pins: mouse_card_quadrature_smoke_test.cpp; pin map in
// MouseCard.h.

#include "M6502.h"
#include "MouseCard.h"
#include "Memory.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>
#include "TestTempPath.h"
#include "MouseLateService.h"

namespace {

std::string writeTempBlob(const std::vector<uint8_t>& bytes,
                           const std::string& nameSuffix)
{
    const std::string path = pom2test::tempPath("pom2_mouse_test_" + nameSuffix);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    f.write(reinterpret_cast<const char*>(bytes.data()),
            static_cast<std::streamsize>(bytes.size()));
    return path;
}

void test_missing_roms_refuses_to_load()
{
    MouseCard card(4);
    assert(!card.loadRoms(pom2test::tempPath("pom2_does_not_exist_slot.bin"),
                          pom2test::tempPath("pom2_does_not_exist_mcu.bin")));
    assert(!card.isReady());
}

void test_size_mismatch_refuses_to_load()
{
    MouseCard card(4);
    std::vector<uint8_t> half(0x400, 0xAA);
    const auto p1 = writeTempBlob(half, "half_slot.bin");
    const auto p2 = writeTempBlob(half, "half_mcu.bin");
    assert(!card.loadRoms(p1, p2));
    assert(!card.isReady());
    std::remove(p1.c_str());
    std::remove(p2.c_str());
}

// Each 256-byte bank is filled with its own signature byte, $A0..$A7.
std::vector<uint8_t> buildBankSignatureRom()
{
    std::vector<uint8_t> rom(0x800, 0);
    for (int bank = 0; bank < 8; ++bank) {
        std::fill(rom.begin() + bank * 0x100,
                  rom.begin() + (bank + 1) * 0x100,
                  static_cast<uint8_t>(0xA0 + bank));
    }
    return rom;
}

// A 2 KB MCU image that parks at once in a BRA self-loop.
std::vector<uint8_t> buildHaltMcuRom()
{
    std::vector<uint8_t> rom(0x800, 0xFF);
    // Code at chip $0080 (file offset $0080): BRA $0080 = $20 $FE
    rom[0x80] = 0x20;
    rom[0x81] = 0xFE;
    // Reset vector at $07FE/$07FF (big-endian) = $0080
    rom[0x7FE] = 0x00;
    rom[0x7FF] = 0x80;
    return rom;
}

void test_slot_rom_bank_select()
{
    const auto slotBytes = buildBankSignatureRom();
    const auto mcuBytes  = buildHaltMcuRom();
    const auto slotPath  = writeTempBlob(slotBytes, "bank_slot.bin");
    const auto mcuPath   = writeTempBlob(mcuBytes,  "halt_mcu.bin");

    Memory mem;
    auto card = std::make_unique<MouseCard>(4);
    assert(card->loadRoms(slotPath, mcuPath));
    assert(card->isReady());
    MouseCard* raw = card.get();
    mem.slotBus().plug(4, std::move(card));
    raw->onReset();

    // CRA / CRB bit 2 selects data (1) or DDR (0) at offsets 0 / 2. Device
    // select at $C0C0: low4 = 0 PRA/DDRA, 1 CRA, 2 PRB/DDRB, 3 CRB.
    const uint16_t devBase = 0xC0C0;     // slot 4
    mem.memWrite(devBase + 1, 0x04);     // CRA = 0x04: data port at offset 0
    mem.memWrite(devBase + 3, 0x04);     // CRB = 0x04: data port at offset 2

    mem.memWrite(devBase + 3, 0x00);     // CRB = 0: access DDR at offset 2
    mem.memWrite(devBase + 2, 0xFF);     // DDRB = all output
    mem.memWrite(devBase + 3, 0x04);     // CRB = 0x04: back to data port

    const struct { uint8_t prb; uint8_t expected; } cases[] = {
        { 0x00, 0xA0 },
        { 0x02, 0xA1 },
        { 0x04, 0xA2 },
        { 0x06, 0xA3 },
        { 0x08, 0xA4 },
        { 0x0A, 0xA5 },
        { 0x0C, 0xA6 },
        { 0x0E, 0xA7 },
    };
    for (const auto& c : cases) {
        mem.memWrite(devBase + 2, c.prb);
        const uint8_t got = mem.memRead(0xC400);     // slot 4 ROM
        if (got != c.expected) {
            std::fprintf(stderr, "bank PRB=$%02X: expected $%02X got $%02X\n",
                c.prb, c.expected, got);
        }
        assert(got == c.expected);
    }

    std::remove(slotPath.c_str());
    std::remove(mcuPath.c_str());
}

void test_signature_passes_through_to_slot_rom()
{
    // The canonical Apple Mouse Card signature bytes at 0x05 / 0x07 / 0x0B /
    // 0x0C (Apple II Mouse Technical Notes), also the ProDOS-style probe points.
    std::vector<uint8_t> slotBytes(0x800, 0xEA);
    // Bank 0 only — offset within bank = same as low byte of Cn00.
    slotBytes[0x05] = 0x38;   // Pascal-style "device firmware" sig
    slotBytes[0x07] = 0x18;
    slotBytes[0x0B] = 0x01;
    slotBytes[0x0C] = 0x20;
    const auto slotPath = writeTempBlob(slotBytes, "sig_slot.bin");
    const auto mcuPath  = writeTempBlob(buildHaltMcuRom(), "sig_mcu.bin");

    Memory mem;
    auto card = std::make_unique<MouseCard>(4);
    assert(card->loadRoms(slotPath, mcuPath));
    MouseCard* raw = card.get();
    mem.slotBus().plug(4, std::move(card));
    raw->onReset();

    // After reset Port B's output is 0: bank 0.
    assert(mem.memRead(0xC405) == 0x38);
    assert(mem.memRead(0xC407) == 0x18);
    assert(mem.memRead(0xC40B) == 0x01);
    assert(mem.memRead(0xC40C) == 0x20);

    std::remove(slotPath.c_str());
    std::remove(mcuPath.c_str());
}

// Locate a repo file from whichever build subdirectory ctest runs in.
std::string firstExisting(const std::vector<std::string>& cands)
{
    namespace fs = std::filesystem;
    for (const auto& p : cands) {
        if (fs::exists(p))            return p;
        if (fs::exists("../" + p))    return "../" + p;
        if (fs::exists("../../" + p)) return "../../" + p;
    }
    return {};
}

// A 2 KB MCU image that drives PB6 low (= slot IRQ asserted, MAME
// mouse.cpp:342-352 @ mame0289 `if (!BIT(data, 6)) raise_slot_irq();`) and then
// parks in a BRA self-loop, as the real firmware does while waiting for the
// host to service the request.
std::vector<uint8_t> buildIrqAssertingMcuRom()
{
    std::vector<uint8_t> rom(0x800, 0xFF);
    uint16_t p = 0x80;
    rom[p++] = 0xA6; rom[p++] = 0x40;   // LDA #$40
    rom[p++] = 0xB7; rom[p++] = 0x05;   // STA $05   DDRB: PB6 = output
    rom[p++] = 0xA6; rom[p++] = 0x00;   // LDA #$00
    rom[p++] = 0xB7; rom[p++] = 0x01;   // STA $01   PB6 latch = 0 -> IRQ
    rom[p++] = 0x20; rom[p++] = 0xFE;   // BRA *-2   park
    rom[0x7FE] = 0x00;
    rom[0x7FF] = 0x80;
    return rom;
}

void test_pending_irq_survives_snapshot()
{
    const auto slotPath = writeTempBlob(buildBankSignatureRom(), "irq_slot.bin");
    const auto mcuPath  = writeTempBlob(buildIrqAssertingMcuRom(), "irq_mcu.bin");

    MouseCard a(4);
    assert(a.loadRoms(slotPath, mcuPath));
    a.onReset();
    assert(!a.slotIrqAsserted());

    // Let the MCU reach its park loop with PB6 held low.
    for (int i = 0; i < 64 && !a.slotIrqAsserted(); ++i) a.advanceCycles(4);
    assert(a.slotIrqAsserted());

    std::vector<uint8_t> blob;
    a.appendSnapshotState(blob);
    assert(!blob.empty());

    // A FRESH card is where a rewind lands: its IRQ line starts released.
    MouseCard b(4);
    assert(b.loadRoms(slotPath, mcuPath));
    b.onReset();
    assert(!b.slotIrqAsserted());

    b.loadSnapshotState(blob.data(), blob.size());
    if (!b.slotIrqAsserted()) {
        std::fprintf(stderr,
            "pending mouse IRQ lost across snapshot restore\n");
    }
    assert(b.slotIrqAsserted());

    // ...and stays so: the restored MCU is parked, so nothing re-runs the
    // port-write callback.
    for (int i = 0; i < 64; ++i) b.advanceCycles(4);
    assert(b.slotIrqAsserted());

    // A foreign blob must leave the card alone rather than misparse it.
    const std::vector<uint8_t> foreign(256, 0xAB);
    std::vector<uint8_t> before;
    b.appendSnapshotState(before);
    b.loadSnapshotState(foreign.data(), foreign.size());
    std::vector<uint8_t> after;
    b.appendSnapshotState(after);
    assert(after == before);

    std::remove(slotPath.c_str());
    std::remove(mcuPath.c_str());
}

// `accel` > 1 seats an accelerator: the CPU clock rises, the bus clock does
// not. The 68705 has its own crystal, so per CPU cycle it must run 1/accel as
// much, and its VBL interrupt with it.
void test_mcu_pacing_ratio(double accel = 1.0)
{
    // Prefer the real 341-0269 firmware: its idle loop is all 10-cycle
    // BRCLRs, the worst case against the 4-14 MCU-cycle budgets
    // advanceCycles actually sees. Fall back to the synthetic park loop so
    // the invariant is still pinned on a ROM-less checkout.
    std::string slotPath = firstExisting({"roms/mouse_341-0270-c.bin"});
    std::string mcuPath  = firstExisting({"roms/mouse_341-0269.bin"});
    std::string tmpSlot, tmpMcu;
    if (slotPath.empty() || mcuPath.empty()) {
        tmpSlot = writeTempBlob(buildBankSignatureRom(), "pace_slot.bin");
        tmpMcu  = writeTempBlob(buildIrqAssertingMcuRom(), "pace_mcu.bin");
        slotPath = tmpSlot;
        mcuPath  = tmpMcu;
    }

    MouseCard card(4);
    assert(card.loadRoms(slotPath, mcuPath));
    card.onReset();
    const double stockHz = 1022727.0;
    card.setCpuClock(stockHz * accel);
    card.setStandardClock(stockHz);
    const double target = 0.5 / accel;

    // A realistic 6502 instruction-cycle mix — advanceCycles is driven per
    // instruction, so every budget is this small.
    static const int kInstrCycles[] = { 2, 3, 4, 2, 5, 6, 3, 4, 2, 7, 4, 2, 3, 6 };
    uint64_t budget = 0;
    for (int i = 0; i < 200000; ++i) {
        const int c = kInstrCycles[i % (sizeof(kInstrCycles) / sizeof(int))];
        budget += static_cast<uint64_t>(c);
        card.advanceCycles(c);
    }

    const double ratio = static_cast<double>(card.mcuCyclesRun()) /
                         static_cast<double>(budget);
    std::printf("  mouse MCU pacing: %llu MCU cycles / %llu CPU cycles"
                " = %.6f (target %.6f)\n",
                static_cast<unsigned long long>(card.mcuCyclesRun()),
                static_cast<unsigned long long>(budget), ratio, target);
    std::fflush(stdout);     // the assert below abort()s without flushing
    if (std::fabs(ratio - target) > 0.001) {
        std::fprintf(stderr,
            "MCU clocked at %.4fx the CPU instead of %.4fx\n", ratio, target);
    }
    assert(std::fabs(ratio - target) <= 0.001);

    if (!tmpSlot.empty()) std::remove(tmpSlot.c_str());
    if (!tmpMcu.empty())  std::remove(tmpMcu.c_str());
}

}  // namespace

// The rate the firmware's VBL-mode interrupt fires at. The Mouse Card has no
// VBL input on a ][+: the MCU times the 60 Hz itself, so the MCU clock IS the
// interrupt rate (a 2:1 MCU:CPU ratio gives 240 Hz). INITMOUSE, SETMOUSE
// $09 (on + VBL interrupt), then SERVEMOUSE on every IRQ for four emulated
// seconds.
void test_vbl_interrupt_rate()
{
    const std::string rom     = firstExisting({"roms/apple2p.rom"});
    const std::string slotRom = firstExisting({"roms/mouse_341-0270-c.bin"});
    const std::string mcuRom  = firstExisting({"roms/mouse_341-0269.bin"});
    if (rom.empty() || slotRom.empty() || mcuRom.empty()) {
        std::printf("  skip: VBL interrupt rate needs the ][+ and Mouse Card ROMs\n");
        return;
    }
    Memory mem; M6502 cpu(&mem); mem.setCpu(&cpu);
    assert(mem.loadAppleIIRom(rom.c_str()));
    auto owned = std::make_unique<MouseCard>(4);
    assert(owned->loadRoms(slotRom, mcuRom));
    MouseCard* m = owned.get();
    mem.slotBus().plug(4, std::move(owned));
    cpu.setCpuMode(M6502::CpuMode::NMOS);
    cpu.hardReset(); mem.slotBus().reset();
    const auto entry = [&](int off) { return mem.memRead(static_cast<uint16_t>(0xC400 + off)); };
    // SEI; LDX #$C4; LDY #$40; JSR $C4xx; NOP; JMP $0309
    const auto call = [&](uint8_t e, uint8_t a) {
        const uint8_t stub[] = {0x78, 0xA2, 0xC4, 0xA0, 0x40, 0x20, e, 0xC4,
                                0xEA, 0x4C, 0x09, 0x03};
        for (unsigned i = 0; i < sizeof(stub); ++i)
            mem.memWrite(static_cast<uint16_t>(0x300 + i), stub[i]);
        cpu.setAccumulator(a); cpu.setProgramCounter(0x300);
        long spent = 0;
        while (cpu.getProgramCounter() != 0x309 && spent < 2'000'000) spent += cpu.run(1);
        assert(cpu.getProgramCounter() == 0x309 && "a Mouse Card entry never returned");
        return spent;
    };
    (void)call(entry(0x19), 0x00);                  // INITMOUSE
    (void)call(entry(0x12), 0x09);                  // SETMOUSE: on + VBL IRQ
    const uint8_t serve = entry(0x13);
    constexpr long kWindow = 1'022'727L * 4;
    long total = 0;
    int edges = 0;
    while (total < kWindow) {
        const uint8_t park[] = {0x78, 0x4C, 0x01, 0x03};  // SEI; JMP $0301
        for (unsigned i = 0; i < sizeof(park); ++i)
            mem.memWrite(static_cast<uint16_t>(0x300 + i), park[i]);
        cpu.setProgramCounter(0x300);
        while (!m->slotIrqAsserted() && total < kWindow) total += cpu.run(1);
        if (total >= kWindow) break;
        ++edges;
        total += call(serve, 0x00);                 // SERVEMOUSE acks it
    }
    const double hz = edges / 4.0;
    std::printf("  mouse VBL interrupt: %d in 4 s = %.1f Hz (target ~60)\n", edges, hz);
    assert(hz > 50.0 && hz < 70.0);

    // Check the 341-0269 behavior behind the HLE motion tests. Leave
    // the IRQ unserved for several timer periods (Apple Mouse TN #4).
    call(entry(0x19), 0);
    call(entry(0x12), 3);
    const auto waitCycles = [&](int cycles) {
        // call() parks at JMP $0309 with IRQs masked.
        while (cycles > 0) cycles -= cpu.run(32);
    };
    waitCycles(20000);
    assert(!m->slotIrqAsserted());
    m->setHostMouse(255, 0, false);
    waitCycles(60000);
    assert(m->slotIrqAsserted());
    call(entry(0x14), 0);
    assert(mem.memRead(0x47C) == 0 && mem.memRead(0x57C) == 0);
    assert(mem.memRead(0x77C) & 0x20);
    call(serve, 0);
    assert(mem.memRead(0x77C) & 2);
    assert(!m->slotIrqAsserted());
    m->setHostMouse(2, 0, false);
    waitCycles(24000);
    assert(m->slotIrqAsserted());
    call(serve, 0);
    waitCycles(40000);
    assert(!m->slotIrqAsserted());
    call(entry(0x14), 0);
    assert(mem.memRead(0x77C) & 0x20);

    pom2test::checkLateMouseService(*m, mem, cpu, [&](uint8_t off) { call(entry(off), 0); });
}

// INITMOUSE on a ][+ polls PIA PB0 for line 191 (MouseCard::beamOnSyncLine)
// and starts the 6805's timer there, so the first VBL-mode interrupt falls at
// one place in the frame whatever the cycle the call was made at. `speed` is
// an accelerator's.
void test_initmouse_finds_the_beam(bool pal, double speed)
{
    const std::string rom     = firstExisting({"roms/apple2p.rom"});
    const std::string slotRom = firstExisting({"roms/mouse_341-0270-c.bin"});
    const std::string mcuRom  = firstExisting({"roms/mouse_341-0269.bin"});
    if (rom.empty() || slotRom.empty() || mcuRom.empty()) {
        std::printf("  skip: INITMOUSE sync needs the ][+ and Mouse Card ROMs\n");
        return;
    }
    const long frame = pal ? 20280 : 17030;
    long lo = frame, hi = 0, worst = 0;
    for (long delay = 0; delay < frame; delay += frame / 23) {
        Memory mem; M6502 cpu(&mem); mem.setCpu(&cpu);
        mem.setVideoStandard(pal ? VideoStandard::PAL : VideoStandard::NTSC);
        const int loaded = mem.loadAppleIIRom(rom.c_str());
        assert(loaded > 0); (void)loaded;
        auto owned = std::make_unique<MouseCard>(4);
        const bool ok = owned->loadRoms(slotRom, mcuRom);
        assert(ok); (void)ok;
        MouseCard* m = owned.get();
        mem.slotBus().plug(4, std::move(owned));
        cpu.setCpuMode(M6502::CpuMode::NMOS);
        cpu.hardReset(); mem.slotBus().reset();
        m->setStandardClock(1'000'000.0);
        m->setMachineCpuClock(1'000'000.0 * speed);
        mem.setVideoClockRatio(1.0 / speed);
        const auto park = [&] {
            const uint8_t s[] = {0x78, 0x4C, 0x01, 0x03};   // SEI; JMP $0301
            for (unsigned i = 0; i < sizeof(s); ++i)
                mem.memWrite(static_cast<uint16_t>(0x300 + i), s[i]);
            cpu.setProgramCounter(0x300);
        };
        const auto call = [&](int off, uint8_t a) {
            const uint8_t s[] = {0x78, 0xA2, 0xC4, 0xA0, 0x40, 0x20,
                                 mem.memRead(static_cast<uint16_t>(0xC400 + off)),
                                 0xC4, 0xEA, 0x4C, 0x09, 0x03};
            for (unsigned i = 0; i < sizeof(s); ++i)
                mem.memWrite(static_cast<uint16_t>(0x300 + i), s[i]);
            cpu.setAccumulator(a); cpu.setProgramCounter(0x300);
            long spent = 0;
            while (cpu.getProgramCounter() != 0x309 && spent < 2'000'000) spent += cpu.run(1);
            assert(cpu.getProgramCounter() == 0x309 && "a Mouse Card entry never returned");
            return spent;
        };
        park();
        for (long c = 0; c < delay * speed; ) c += cpu.run(1);
        worst = std::max(worst, call(0x19, 0x00));      // INITMOUSE
        call(0x12, 0x09);                               // SETMOUSE: on + VBL IRQ
        park();
        long c = 0;
        while (!m->slotIrqAsserted() && c < 2'000'000) c += cpu.run(1);
        assert(m->slotIrqAsserted());
        const long at = static_cast<long>(mem.videoNow() % static_cast<uint64_t>(frame));
        lo = std::min(lo, at); hi = std::max(hi, at);
    }
    std::printf("  INITMOUSE on a ][+ (%s, x%g): first VBL interrupt at %ld-%ld of %ld,"
                " %ld cycles at worst\n", pal ? "PAL" : "NTSC", speed, lo, hi, frame, worst);
    assert(hi - lo < 200);
    // About 92 000 cycles of clearing page 1 and handshakes, one frame of
    // waiting; far under the ROM's own give-up point (some 2.9 million).
    assert(worst < 100'000 + 2 * frame * speed);
}

int main()
{
    test_missing_roms_refuses_to_load();
    test_size_mismatch_refuses_to_load();
    test_slot_rom_bank_select();
    test_signature_passes_through_to_slot_rom();
    test_pending_irq_survives_snapshot();
    test_mcu_pacing_ratio();
    test_mcu_pacing_ratio(4.0);   // Zip Chip / //c+ CGGA
    test_vbl_interrupt_rate();
    test_initmouse_finds_the_beam(/*pal=*/false, 1.0);
    test_initmouse_finds_the_beam(/*pal=*/true, 1.0);
    test_initmouse_finds_the_beam(/*pal=*/false, 4.0);

    std::printf("OK mouse_card_smoke\n");
    return 0;
}
