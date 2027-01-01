// Copyright (C) 2026 VERHILLE Arnaud
// POM2 — SPDX-License-Identifier: GPL-3.0-or-later
// Game-port bit 7, including the cassette-input mirror at $C068.
// Called by softSwitchAccess with the low address resolved to $60-$67;
// the caller adds the floating bus on the remaining seven bits.
#include "Memory.h"
#include "CassetteDevice.h"
#include "M6502.h"

uint8_t Memory::gamePortReadBit7(uint8_t mirrored)
{
    if (joyportActive()) {
        if (mirrored >= 0x61 && mirrored <= 0x63)
            return joyport_.readButton(mirrored - 0x61, display.an0, an1);
        // No potentiometers in this Atari-only configuration.
        if (mirrored >= 0x64 && mirrored <= 0x67) return 0x80;
    }
    switch (mirrored) {
        case 0x61: return paddles_.button0(!iieMode) ? 0x80 : 0x00;
        case 0x62: return paddles_.button1(!iieMode) ? 0x80 : 0x00;
        // Shift-key mods: //e (not //c) and ][/][+ wirings, PaddleInputs.h.
        case 0x63: return paddles_.button2(iieMode && !iicProfile_, !iieMode) ? 0x80 : 0x00;
        case 0x64: case 0x65: case 0x66: case 0x67: {
            const int idx = mirrored - 0x64;
            if (const int w = paddles_.wiredPaddle(idx, !iieMode); w >= 0) return w ? 0x80 : 0x00;
            return paddles_.discharging(idx, stockSincePaddleStrobe(idx)) ? 0x80 : 0x00;
        }
        case 0x60:
            // $C068 mirrors $C060 (cassette comparator) per the
            // same `.mirror(0x8)` cited above — only a literal
            // $C060 access takes the dedicated branch earlier.
            // Returning a hard 0 here clamped bit 7 low, so a
            // tape-read loop polling $C068 never saw the
            // comparator flip and entropy loops keyed on N were
            // deterministic.
            // Fenced off the //c the same way the literal $C060
            // branch above is — the mirror must not be the back
            // door into a deck the machine does not have.
            // There $C068 reads the 80/40 switch, as $C060 does: only A0-A2
            // reach the 74LS251 ([B] Apple //c schematic 050-0093-A sheet 3,
            // page image; so $C06B/$C06E/$C06F mirror too). The manual calls
            // $C068-$C06F "reserved".
            if (iicProfile_)
                return iic40ColSwitch_ && !iicProfile_->isIIcPlus() ? 0x80 : 0x00;
            return cassette ? static_cast<uint8_t>(cassette->readTapeInput() & 0x80)
                            : uint8_t{0x80};
        default: return 0;  // unreachable: mirrored ∈ $60-$67
    }
}

void Memory::setVideoClockRatio(double r)
{
    if (!(r > 0.0) || r == vRatio_) return;
    // The part of a cycle the old speed leaves over goes on with the new
    // one: dropped at each change, a TransWarp loop that opens a slot
    // window every few instructions ran the beam up to 3.5 % late.
    const double at = static_cast<double>(cycleCounter - vAnchorCpu_) * vRatio_ + vAnchorFrac_;
    vAnchorVideo_ = videoNow();
    vAnchorFrac_  = at - std::floor(at);
    vAnchorCpu_   = cycleCounter;
    vRatio_       = r;
    rederiveVideoThreshold();
}

uint64_t Memory::stockSincePaddleStrobe(int idx) const
{
    // While a card holds the CPU the crystal is the beam's clock: its
    // speed changes inside the span (the 1 MHz window its $C070 trigger
    // opens), and dividing the span by the speed of the moment made an
    // axis that had timed out charge again.
    const uint64_t strobed = paddles_.strobeVideo(idx);
    if (strobed != pom2::PaddleInputs::kNoStrobe && slots.acceleratorHoldsCpu() && strobed <= videoAccessCycle())
        return videoAccessCycle() - strobed;
    return stockSinceCycle(paddles_.latchCycle(idx));
}

// The cassette input ($C060, read beside the game port) and its output are
// on the crystal's time too, like the paddles above.
void Memory::cassetteAdvanceCycles(int cycles)
{
    // The deck runs on the crystal, like the beam: under an accelerator the
    // $C060 bit and the $C020 pulses are timed in BEAM cycles (until
    // 2026-11-30, CPU cycles: a tape under a 4 MHz Zip played 4x fast).
    if (vRatio_ == 1.0) {
        cassetteBeamValid_ = false;
        cassette->advanceCycles(cycles);
        return;
    }
    const uint64_t beam = videoNow();
    if (!cassetteBeamValid_ || beam < cassetteBeam_ || beam - cassetteBeam_ > (1u << 24)) {
        cassetteBeamValid_ = true;   // first accelerated instruction, or a time jump
        cassetteBeam_ = videoCycleAt(cycleCounter - static_cast<uint64_t>(cycles));
        if (cassetteBeam_ > beam) cassetteBeam_ = beam;
    }
    const uint64_t span = beam - cassetteBeam_;
    cassetteBeam_ = beam;
    if (span > 0) cassette->advanceCycles(static_cast<int>(span));
}

// ── An accelerator's speed changes, at the instruction that makes them ──
// The controller reads the multiplier at the start of each CPU slice
// (EmulationController::chunkMultiplierLocked). For that to be EXACT — and
// independent of where the host's pacing cuts the worker's ticks (the
// host-pacing law, `pacing_invisible`) — every change ends the slice where
// it happens: an access that switches the chip (a $C05A / $C05B write, a
// speaker click or a slot access opening a slow-down window, a TransWarp
// $C074) stops the CPU at that instruction's end (M6502::stop: the run loop
// already tests it per instruction, nothing added to the bus path), and a
// window running out by itself is a slice boundary the controller cuts
// (cyclesToAcceleratorChange). The new speed then takes effect on the first
// instruction boundary after the change, at x1, x2 or 10 % alike — sooner
// than the per-chunk sampling before 2026-11-30, which could lag a change
// by up to a 4096-cycle chunk.
void Memory::requestSliceEnd()
{
    // The 6502's run loop tests `running` per instruction; a bus master's
    // (a Z80 card holding the bus: SoftCard, ALS) is driven step by step by
    // the controller while a speed can change, and tests this flag.
    sliceEndRequested_ = true;
    if (cpu) cpu->stop();
}

bool Memory::takeSliceEndRequest()
{
    const bool was = sliceEndRequested_;
    sliceEndRequested_ = false;
    return was;
}

bool Memory::speedMayChange() const
{
    // A socket chip (Zip, FASTChip, the //c Plus's CGGA) or an accelerator
    // CARD (the TransWarp, the bus snooper) is fitted.
    return activeAccel() != nullptr || slots.busSnooper() != nullptr;
}

uint64_t Memory::cyclesToAcceleratorChange() const
{
    const pom2::CpuSocketAccelerator* a = timingAccel();
    if (!a) return pom2::CpuSocketAccelerator::kNoChange;
    const uint64_t at = a->speedChangeAt(cycleCounter);
    if (at == pom2::CpuSocketAccelerator::kNoChange || at <= cycleCounter)
        return pom2::CpuSocketAccelerator::kNoChange;
    return at - cycleCounter;
}

bool Memory::accelRead(pom2::CpuSocketAccelerator& a, uint16_t addr, uint8_t& v)
{
    const double before = a.cpuSpeedMultiplier(cycleCounter);
    const bool took = accelIoRead(a, addr, v);
    if (a.cpuSpeedMultiplier(cycleCounter) != before) requestSliceEnd();
    return took;
}

// The access is made by an instruction the chip runs from its cache. Only the
// 6502 in the socket has one: not an accelerator card's, a Z80, nor the host
// (Paint's display hold, the debugger), whose parked PC names nothing.
bool Memory::accelCached(pom2::CpuSocketAccelerator& a, uint16_t addr)
{
    return cpu && !unattributedAccess_ && timingAccel() == &a && !slots.dmaClaimant() &&
           a.staysInChip(static_cast<uint8_t>(addr), accelNow(), cpu->getProgramCounter());
}

bool Memory::accelWrite(pom2::CpuSocketAccelerator& a, uint16_t addr, uint8_t value)
{
    const bool kept = accelCached(a, addr);
    const double before = a.cpuSpeedMultiplier(cycleCounter);
    a.ioWrite(static_cast<uint8_t>(addr), value, accelNow());
    if (a.cpuSpeedMultiplier(cycleCounter) != before) requestSliceEnd();
    if (unlockWatch_ || addr == 0xC05A) refreshUnlockWatch();
    return kept;
}

// One access a slot accelerator makes at the Apple's 1 MHz: $C000-$CFFF, or a
// write to screen RAM (TranswarpCard.h § The 1 MHz cycles). The card answers in
// its own cycles and the instruction under way lasts that much longer, so
// every device, the beam and the frame budget see the time pass. Called on
// the slow paths only. A card's own processor (SoftCard) has no 6502
// instruction to lengthen: not charged. Nor has the host when it says so
// (setUnattributedAccess: the debugger, Paint, the SDK). A block the host
// writes for the guest inside an instruction (FujiNetCard) is bounded: an
// instruction's own accesses, eight at most, never reach kMaxOwed.
void Memory::noteSlowBusCycle()
{
    SlotPeripheral* card = slots.busSnooper();
    constexpr int kMaxOwed = 40;
    if (!card || !cpu || unattributedAccess_ || cpu->getCurrentInstructionCycles() >= kMaxOwed) return;
    // Another card may hold the whole machine below its clock (the Mountain
    // MusicSystem's DMA): the bus is the slower one, and nothing is owed.
    if (slots.dmaClaimant() || slots.cpuSpeedMultiplier() <= 1.0) return;
    cpu->setInFlightCycles(cpu->getCurrentInstructionCycles() + card->slowBusCycle(accessCycle()));
}

// While a Zip counts its four $5A writes, ANY other write cancels the count
// (ZipChip.h). flatBus_, which memWrite's fast path already tests, sends every
// write to memWriteSlow for that moment: nothing is added to the hot path.
void Memory::refreshUnlockWatch()
{
    unlockWatch_ = accel_ && accel_->unlockUnderWay();
    refreshBusFlags();
}

void Memory::noteUnlockWrite(uint16_t addr)
{
    if (addr >= 0xC000 && addr <= 0xC0FF) return;   // the chip gets it from accelWrite
    if (accel_) accel_->cancelUnlock();
    refreshUnlockWatch();
}

// The socket part and the CPU it puts in the socket (Memory.h). Seating reads
// fitsAppleII and fitsAppleIIc once, so activeAccel's ][ and //c arms cost no
// virtual call per access.
void Memory::setCpuSocketAccelerator(pom2::CpuSocketAccelerator* a)
{
    accel_ = a;
    accelOnII_ = a && a->fitsAppleII();
    accelOnIIc_ = a && a->fitsAppleIIc();
    refreshUnlockWatch();
    syncSocketCpu();
}

// The chip IS the CPU while it is decoded on this machine. A Zip DISABLED by
// the program ($C05A) or by Esc at power-up still sits in the socket, so the
// CPU stays its 65C02: only activeAccel() decides, never the chip's speed.
// A part installed where activeAccel() refuses it (a FASTChip in a //c) changes
// nothing. The machine's own mode (M6502::getCpuMode: settings, snapshots,
// the SDK's state check) is left alone.
void Memory::syncSocketCpu()
{
    if (!cpu) return;
    const pom2::CpuSocketAccelerator* a = activeAccel();
    cpu->setSocketCmos(a && a->runsOwn65C02());
}

// The Zip's $C05E STATEREG-like byte. [B] ZIP.MANUAL Table 2 (ZipChip.h
// § Sources): bit 0 ROMRD, 1 RAMBNK, 2 PAGE2, 3 HIRES, 4 80STORE, 5 MWR*,
// 6 MRD*, 7 ALTZP. [A by report] ZIPTEST test 9 checks each against $C011-
// $C01D, bits 0-1 inverted. [D] MAME apple2e.cpp:2224-2232 @ mame0289, same.
// On a ][ / ][+ bits 4-7 (ALTZP, RAMRD, RAMWRT, 80STORE) read 0: the
// switches do not exist and iieMemMode stays 0 there (softSwitchAccess sends
// $C001-$C00B writes to the //e handler only under iieMode). Bits 0-1 follow
// the language card, which POM2's ][ / ][+ always have (MemoryLanguageCard.cpp),
// bits 2-3 PAGE2 and HIRES. [F] Whether the chip's own decoder latches the
// $C000-$C00B writes itself in a ][+ and reports them here is not known;
// settled by STA $C001/$C003/$C005/$C009, then an unlocked $C05E read, on a
// real ][+ with a Zip Chip.
uint8_t Memory::zipStateByte() const
{
    return static_cast<uint8_t>(
        ((iieMemMode & MF_ALTZP)   ? 0x80 : 0) | ((iieMemMode & MF_RAMRD) ? 0x40 : 0) |
        ((iieMemMode & MF_RAMWRT)  ? 0x20 : 0) | ((iieMemMode & MF_80STORE) ? 0x10 : 0) |
        (display.hiRes ? 0x08 : 0) | (display.page2 ? 0x04 : 0) |
        (lcBank2Active ? 0 : 0x02) | (lcReadRam ? 0 : 0x01));
}

// A read the Zip answers: the motherboard switch still acts unless the chip
// says it runs from cache (ReadResult::skipMotherboard, staysInChip).
bool Memory::accelIoRead(pom2::CpuSocketAccelerator& a, uint16_t addr, uint8_t& v)
{
    const uint8_t low = static_cast<uint8_t>(addr);
    const auto r = a.ioRead(low, accelNow(), low == 0x5E ? zipStateByte() : 0,
                            videoAccessCycle());
    if (!r.answer) return false;
    if (!accelCached(a, addr) && !r.skipMotherboard) (void)softSwitchAccess(addr, false, 0);
    v = r.value;
    return true;
}
