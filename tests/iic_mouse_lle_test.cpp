// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
// Run the unmodified //c firmware through the production factory. Raw
// X0/Y0 transitions, IRQ acknowledgement, snapshots and host input are
// checked independently before INITMOUSE/SETMOUSE/READMOUSE integration.
#include "M6502.h"
#include "Memory.h"
#include "IIcMouse.h"
#include "SlotCardFactory.h"

#include <cassert>
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>

static std::string locate(std::string_view name)
{
    for (const char* prefix : {"", "../", "../../"}) {
        const auto path = std::string(prefix) + std::string(name);
        if (std::filesystem::exists(path)) return path;
    }
    return {};
}

// Same drawing: the enable is the latch's D input, so $C058 leaves a flag that
// is set, and the next active edge clears it.
static void maskedEdgeClearsTheFlag()
{
    IIcMouse mouse;
    uint8_t out = 0;
    auto access = [&](uint8_t low) { mouse.iicMouseAccess(low, false, false, 0, out); return (out & 0x80) != 0; };
    access(0x59);
    mouse.setHostMouse(1, 0, false);
    mouse.advanceCycles(2 * 65);
    assert(access(0x15) && mouse.slotIrqAsserted());
    access(0x58);
    assert(access(0x15) && mouse.slotIrqAsserted());
    mouse.setHostMouse(3, 0, false);
    mouse.advanceCycles(6 * 65);
    assert(!access(0x15) && !mouse.slotIrqAsserted());
}

static void exercise(pom2::SystemProfile profile, const std::string& rom)
{
    const auto& cfg = pom2::profileConfig(profile);
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    mem.setVideoStandard(cfg.videoStandard);
    assert(mem.loadAppleIIRom(rom.c_str(), true));
    pom2::SlotCardFactory factory(locate);
    auto result = factory.create({"iicmouse", 4, true, profile});
    assert(result.card && !result.fallback);
    auto* mouse = dynamic_cast<IIcMouse*>(result.card.get());
    assert(mouse);
    const int slot = mouse->getSlot();
    const uint16_t cn = 0xC000 + slot*0x100;
    const uint8_t hi = uint8_t(cn >> 8);
    mem.slotBus().plug(4, std::move(result.card));
    cpu.setCpuMode(M6502::CpuMode::CMOS);

    mem.resetSoftSwitches();
    assert(!(mem.memRead(0xC040) & 0x80));
    mem.memWrite(0xC059, 0); // IOUDIS set: annunciator, not mouse enable
    assert(!(mem.memRead(0xC040) & 0x80));
    mem.memWrite(0xC07F, 0);
    mem.memWrite(0xC059, 0);
    assert(mem.memRead(0xC040) & 0x80);
    mouse->setHostMouse(1, 255, false); // X forward, Y backward (8-bit wrap)
    mem.advanceCycles(64);
    assert(!mouse->slotIrqAsserted());
    mem.advanceCycles(1);
    assert(mouse->slotIrqAsserted());
    assert(mem.memRead(0xC015) & 0x80);
    // [B] Apple drawing SK3518-00 sheet 2: IRQ is the OR of the latches, and
    // only $C048-$C04F or RESET clears those. Reading the flags does not.
    assert(mouse->slotIrqAsserted());
    assert(mem.memRead(0xC017) & 0x80);
    assert(mouse->slotIrqAsserted());
    {   // The read travels: a restored latch is as read as the saved one.
        std::vector<uint8_t> read, again;
        mouse->saveIicMouseState(read);
        assert(read[13] == 0 && mouse->loadIicMouseState(read.data(), read.size()));
        assert(mouse->slotIrqAsserted());
        mouse->saveIicMouseState(again);
        assert(again == read);
    }
    assert(mem.memRead(0xC066) & 0x80);
    assert(mem.memRead(0xC067) & 0x80);
    (void)mem.memRead(0xC048);
    assert(!mouse->slotIrqAsserted());
    assert(!(mem.memRead(0xC015) & 0x80));
    assert(!(mem.memRead(0xC017) & 0x80));
    mem.memWrite(0xC05D, 0); mem.memWrite(0xC05F, 0); // select falling edges
    assert(mem.memRead(0xC042) & 0x80);
    assert(mem.memRead(0xC043) & 0x80);
    mouse->setHostMouse(2, 254, true);
    mem.advanceCycles(65);
    cpu.setIrqLine(M6502::IRQ_SRC_VBL, true);
    assert(mouse->slotIrqAsserted());
    // [B] IIc Technical Reference (1986) Fig. 11-35: same travel, falling
    // edge, so the direction bits read the other way round.
    assert(!(mem.memRead(0xC066) & 0x80));
    assert(!(mem.memRead(0xC067) & 0x80));
    (void)mem.memRead(0xC017);
    assert(mouse->slotIrqAsserted());
    (void)mem.memRead(0xC048);
    assert(cpu.getIrqSourceMask() == (1u << M6502::IRQ_SRC_VBL));
    (void)mem.memRead(0xC070);
    assert(cpu.getIrqSourceMask() == 0);
    assert(!(mem.memRead(0xC063) & 0x80)); // button is active low
    assert((mem.memRead(0xC06B) & 0x80) == (mem.memRead(0xC063) & 0x80));

    // Save a pending edge halfway through a sampling period. Memory's
    // snapshot must include this motherboard state, not just rewind SLOT4.
    (void)mem.memRead(0xC048);
    mem.memWrite(0xC05C, 0); mem.memWrite(0xC05E, 0);
    mouse->setHostMouse(3, 253, true);
    mem.advanceCycles(32);
    std::vector<uint8_t> saved;
    mem.appendSnapshotState(saved);
    mem.advanceCycles(33);
    assert(mouse->slotIrqAsserted());
    (void)mem.memRead(0xC048);
    assert(mem.loadSnapshotState(saved.data(), saved.size()));
    assert(!mouse->slotIrqAsserted());
    mem.advanceCycles(32);
    assert(!mouse->slotIrqAsserted());
    mem.advanceCycles(1);
    assert(mouse->slotIrqAsserted());
    std::vector<uint8_t> pending;
    mouse->saveIicMouseState(pending);
    // [B] IIc Technical Reference (1986) p. 354: $C048-$C04F all reset both
    // interrupts, read or written; $C047 does not.
    (void)mem.memRead(0xC047);
    assert(mouse->slotIrqAsserted());
    for (uint16_t a = 0xC048; a <= 0xC04F; ++a)
        for (const bool write : {false, true}) {
            assert(mouse->loadIicMouseState(pending.data(), pending.size()));
            assert(mouse->slotIrqAsserted());
            if (write) mem.memWrite(a, 0); else (void)mem.memRead(a);
            assert(!mouse->slotIrqAsserted());
        }
    assert(mouse->loadIicMouseState(pending.data(), pending.size()));
    assert(mouse->slotIrqAsserted());
    auto bad = pending; bad[14] = 65;
    assert(!mouse->loadIicMouseState(bad.data(), bad.size()));
    // The stale-latch counter travels too (byte 19, bug hunt 2026-11-01
    // round 4); a 19-byte blob from before it still loads, a counter past
    // the saturation point does not.
    assert(pending.size() == 20);
    assert(mouse->loadIicMouseState(pending.data(), 19));
    auto badCount = pending; badCount[19] = 200;
    assert(!mouse->loadIicMouseState(badCount.data(), badCount.size()));
    assert(mouse->loadIicMouseState(pending.data(), pending.size()));
    assert(mouse->slotIrqAsserted()); // invalid restore is inert

    auto call = [&](uint8_t index, uint8_t a) {
        const uint8_t entry = mem.memRead(cn + index);
        // Standard ProDOS mouse calling convention; the RTS must return
        // to $0309 within a bounded budget. Native IOU motion requires IRQs.
        const uint8_t stub[] = {0x58, 0xA2, hi, 0xA0, uint8_t(slot*16),
                               0x20, entry, hi, 0xEA, 0x4C, 0x09, 0x03};
        for (unsigned i = 0; i < sizeof(stub); ++i) mem.memWrite(0x300+i, stub[i]);
        cpu.setAccumulator(a);
        cpu.setProgramCounter(0x300);
        int budget = 200000;
        while (cpu.getProgramCounter() != 0x309 && budget > 0) budget -= cpu.run(1);
        if (budget <= 0) std::fprintf(stderr, "%s: mouse entry %02x stuck at %04x\n",
                                     rom.c_str(), entry, cpu.getProgramCounter());
        assert(budget > 0);
    };
    auto coord = [&](uint16_t low) {
        return mem.memRead(low+slot) | (mem.memRead(low+0x100+slot) << 8);
    };
    for (int reset = 0; reset < 2; ++reset) {
        mouse->setHostMouse(0, 0, false);
        mem.resetSoftSwitches();
        cpu.hardReset();
        for (int i=0; i<256; ++i)
            assert(mem.memRead(cn+i) == mem.internalIORomData()[cn-0xC000+i]);
        mem.slotBus().reset();
        call(0x19, 0); // native INITMOUSE
        call(0x12, 1); // polling API; the IOU still needs native hardware IRQs
        call(0x14, 0); // READMOUSE
        const int x = coord(0x478), y = coord(0x4F8);
        {
            // The clamp window MouseCoordinator::IIcSnapshot reads for the
            // absolute cursor sync: both the //c (port 4) and the //c+
            // (port 7) ROM keep it in the column-5 holes; INITMOUSE resets
            // it to 0..1023.
            auto clamp = [&](uint16_t low) {
                return mem.memRead(low+5) | (mem.memRead(low+0x100+5) << 8);
            };
            assert(clamp(0x478) == 0 && clamp(0x4F8) == 0);
            assert(clamp(0x678) == 1023 && clamp(0x6F8) == 1023);
        }
        // The ROM counts the selected edge once per complete X0/Y0 period
        // (two transitions). Give its IRQ handler time to service each edge.
        // `setHostMouse` therefore queues TWO steps per commanded cursor unit,
        // so a host unit is a guest unit — the same contract `mouseaw` answers
        // for the identical drive (iic_mouse_firmware_test). Queuing one per
        // unit made the //c cursor travel half as far as the //e's.
        for (int step=1; step<=20; ++step) {
            mouse->setHostMouse(step, std::min(step,12), true);
            cpu.run(2000);
        }
        call(0x14, 0);
        assert(coord(0x478) == x+20 && coord(0x4F8) == y+12);
        assert(mem.memRead(0x778+slot) & 0x80); // current button
        mouse->setHostMouse(20, 12, false);
        call(0x14, 0);
        assert(!(mem.memRead(0x778+slot) & 0x80));

        // A fast drag: 100 units per axis in ONE host event. The IOU used to emit a
        // transition every scanline regardless of the IRQ handler, so most
        // edges landed while the previous one was still latched and the
        // firmware counted ~40% of the move (A2DeskTop could not reach the
        // screen edges). Pending latches now hold the queue: every unit lands.
        mouse->setHostMouse(120, 112, false);
        cpu.run(400000);
        call(0x14, 0);
        assert(coord(0x478) == x+120 && coord(0x4F8) == y+112);
    }
    std::printf("PASS mouse firmware: %s, profile %d\n", rom.c_str(), int(profile));
}

// No IOU mouse in slot 4 (an AppleWin-HLE `mouseaw`, or an empty slot): the
// //c's IOU still answers $C015 / $C017 with its X0/Y0 interrupt flags, clear
// (MAME c000_iic_r). They used to fall through to the //e's RDCXROM /
// RDC3ROM — and INTCXROM is forced on a //c, so $C015 read a phantom mouse
// X interrupt on every poll.
static void noIouMouseReadsClearFlags(const std::string& rom)
{
    Memory mem;
    M6502 cpu(&mem);
    mem.setCpu(&cpu);
    mem.setIIEMode(true);
    assert(mem.loadAppleIIRom(rom.c_str(), true));
    assert(mem.isIIcClass());
    mem.resetSoftSwitches();
    assert(!(mem.memRead(0xC015) & 0x80) && "phantom X0 interrupt without an IOU mouse");
    assert(!(mem.memRead(0xC017) & 0x80) && "phantom Y0 interrupt without an IOU mouse");
}

// 2026-12-01. The IOU steps the quadrature once per scanline of the BEAM. On
// a //c Plus at 4 MHz advanceCycles gets ~3.9 CPU cycles per bus tick, and
// counting 65 of them as a line stepped the mouse ~3.9 times per line. Under
// the fan-out's clocks the card counts bus ticks: twenty queued steps need
// twenty lines at 4x as at 1x; a card given no clock keeps the old count.
static void stepsOncePerBeamLine()
{
    const double bus = 1022727.0;
    for (double mul : {1.0, 4.0}) {
        IIcMouse m;
        m.setStandardClock(bus);
        m.setCpuClock(bus * mul);
        m.setMachineCpuClock(bus * mul);
        m.setHostMouse(10, 0, false);                    // ten units: twenty X0 transitions
        assert(!m.hostDrained());
        const int line = static_cast<int>(65 * mul);     // CPU cycles per beam line
        for (int i = 0; i < 19; ++i) m.advanceCycles(line);
        assert(!m.hostDrained() && "nineteen lines are nineteen steps, at any accelerator speed");
        m.advanceCycles(line);
        assert(m.hostDrained());
    }
    std::printf("  ok: the IOU mouse steps once per beam line under a 4x accelerator\n");
}

int main()
{
    maskedEdgeClearsTheFlag();
    stepsOncePerBeamLine();
    using P = pom2::SystemProfile;
    const struct { P profile; const char* rom; } cases[] = {
        {P::AppleIIc, "roms/apple2c-32Kv0.rom"},
        {P::AppleIIc, "roms/apple2c-16K.rom"},
        {P::AppleIIcPlus, "roms/apple2cp.rom"},
        {P::AppleIIcPAL, "roms/apple2c-32Kv0.rom"},
    };
    int tested = 0;
    for (const auto& c : cases) {
        const auto rom = locate(c.rom);
        if (rom.empty()) {   // in tools/test_media.sha256: a missing one is said
            std::printf("SKIP iic_mouse_lle: %s not found\n", c.rom);
            continue;
        }
        exercise(c.profile, rom);
        noIouMouseReadsClearFlags(rom);
        ++tested;
    }
    return tested ? 0 : 77;
}
