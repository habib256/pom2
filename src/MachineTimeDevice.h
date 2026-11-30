// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// MachineTimeDevice — a peripheral that lives on the host side of a cable but
// in the MACHINE's time: the ImageWriter's mechanism behind the printer
// cards (PrinterMechanism.h). The host-pacing law (HostPacing.h, CLAUDE.md):
// seen from inside the machine, nothing distinguishes a x2 universe from a
// normal one, so a peripheral whose timing a program can see — the printer's
// BUSY line — must advance on emulated time and nothing else, and must change
// what the guest sees at the same emulated instant whatever the host's pacing
// cuts the worker's ticks into.
//
// The controller drives it from the one funnel both CPU drivers go through
// (EmulationController::runCpuSlice), with `stateMutex` held, in BEAM cycles
// (`Memory::videoNow`: the crystal's clock, which neither the speed menu nor
// an accelerator moves):
//
//   * `beamUntilNextEvent` before each slice: how far ahead the device will
//     next change something the guest can see. The slice is cut there, so the
//     change lands on the first instruction boundary at or after that beam
//     cycle — a point of the machine's own timeline, not of the host's.
//   * `advanceTo(mem, due)` after each slice: catch up to the machine's now.
//     `due` says an event fell in this slice; the device must then apply it
//     (it may block on its own lock). Otherwise it may skip the call if its
//     lock is busy: its time accounting is associative, so the next call
//     catches up exactly.
//   * `onCardAccess(mem, n)` from a card, inside the access: a byte handed
//     over is taken at once, and a status read sees the device as it stands
//     at that instruction (SlotBus::syncPrinter) — never as of a slice's end.
//
// Nothing here is saved. A host with no such device (the SDK, pom2_headless)
// installs none and nothing changes.

#ifndef POM2_MACHINE_TIME_DEVICE_H
#define POM2_MACHINE_TIME_DEVICE_H

#include <cstdint>

class Memory;

namespace pom2 {

class MachineTimeDevice
{
public:
    static constexpr uint64_t kNoEvent = ~uint64_t{0};
    virtual ~MachineTimeDevice() = default;

    /// Beam cycles from `beamNow` to the next guest-visible change, or
    /// kNoEvent. CPU thread, `stateMutex` held.
    virtual uint64_t beamUntilNextEvent(uint64_t beamNow) = 0;
    /// Advance to `mem.videoNow()`. CPU thread, `stateMutex` held.
    virtual void advanceTo(Memory& mem, bool due) = 0;
    /// A card's access, inside it: `newBytes` the bytes it just put in its
    /// spool, -1 for a status read. The device is brought to `mem.videoNow()`
    /// before the access is answered. CPU thread, `stateMutex` held.
    virtual void onCardAccess(Memory& mem, int newBytes) = 0;
    /// The speed menu's pacing k (HostPacing.h), for what the device makes
    /// HEARD: its noise follows the universe's time like every sound.
    /// Under `stateMutex` (EmulationController::applyClockLocked).
    virtual void setHostPacing(double k) { (void)k; }
};

} // namespace pom2

#endif // POM2_MACHINE_TIME_DEVICE_H
