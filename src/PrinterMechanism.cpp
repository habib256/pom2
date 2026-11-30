// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud

#include "PrinterMechanism.h"

#include "CpuClock.h"
#include "ImageWriter.h"
#include "Memory.h"
#include "PrinterCoordinator.h"
#include "PrinterSoundSink.h"

#include <algorithm>

namespace pom2 {

PrinterMechanism::PrinterMechanism(ImageWriter& printer, PrinterCoordinator& cable)
    : printer_(printer), cable_(cable)
{
}

std::vector<uint8_t> PrinterMechanism::takePostScript()
{
    std::vector<uint8_t> out;
    out.swap(postScript_);
    return out;
}

void PrinterMechanism::queueHostBytes(Memory& mem, const uint8_t* data, std::size_t n)
{
    std::lock_guard<std::mutex> lk(mtx_);
    advanceLocked(mem);                     // the mechanism at the machine's now
    printer_.queueBytes(data, n);
    advanceLocked(mem);                     // BUSY, and the next event, with them
}

uint64_t PrinterMechanism::beamUntilNextEvent(uint64_t beamNow)
{
    const uint64_t at = eventAt_.load(std::memory_order_acquire);
    if (at == kNoEvent) return kNoEvent;
    return at > beamNow ? at - beamNow : 0;
}

void PrinterMechanism::advanceTo(Memory& mem, bool due)
{
    if (due) {
        std::lock_guard<std::mutex> lk(mtx_);
        advanceLocked(mem);
        return;
    }
    // A plain slice end: the UI may be drawing the paper. Skipping is exact
    // — the mechanism's time is associative and the next call catches up —
    // and nothing the guest sees changes between two events.
    std::unique_lock<std::mutex> lk(mtx_, std::try_to_lock);
    if (lk.owns_lock()) advanceLocked(mem);
}

void PrinterMechanism::onCardAccess(Memory& mem, int newBytes)
{
    // A status read: only the handshake makes a printer line something the
    // guest reads. A strobe is always taken at once — a byte left for the
    // slice's end would be dated by the host's cut, and a new source's first
    // drain would have to guess which bytes were old backlog.
    if (newBytes < 0 && !backPressure()) return;
    std::lock_guard<std::mutex> lk(mtx_);
    const uint64_t previous = eventAt_.load(std::memory_order_relaxed);
    advanceLocked(mem, newBytes > 0 ? newBytes : 0);
    // A strobe can fill the buffer during a running slice. Recompute its
    // budget before the next instruction so the ACK edge can raise an IRQ
    // even when the guest never polls the card.
    if (eventAt_.load(std::memory_order_relaxed) < previous) mem.requestSliceEnd();
}

void PrinterMechanism::setHostPacing(double k)
{
    if (PrinterSoundSink* s = sound_.load(std::memory_order_acquire)) s->setHostPacing(k);
}

void PrinterMechanism::advanceLocked(Memory& mem, int justSpooled)
{
    // The crystal's clock: the mechanism's timebase is the beam's, so one
    // advance is one span of the machine's time whatever the standard.
    const double hz = static_cast<double>(pom2VideoTiming(mem.videoStandard()).cpuClockHz);
    if (printer_.timebase() != hz) printer_.setTimebase(hz);
    const uint64_t now = mem.videoNow();
    // A machine that went back (a rewind, a session load) does not unprint:
    // the mechanism picks up from the new now. A jump forward (a load) is
    // bounded to a minute of mechanism time.
    if (!haveLast_ || now < lastBeam_) { lastBeam_ = now; haveLast_ = true; }
    const uint64_t cap = static_cast<uint64_t>(60.0 * hz);
    printer_.advance(std::min(now - lastBeam_, cap));
    lastBeam_ = now;

    // What the cable spooled since, and the BUSY it makes. A Centronics
    // printer let off BUSY prints the byte it held, which is one more to
    // take: hence twice at most.
    const bool postScript = printer_.modelProfile().lineage == IwLineage::PostScript;
    bool busy = false;
    for (int pass = 0; pass < 2; ++pass) {
        auto batch = cable_.drainLocked(mem.slotBus(), pass == 0 ? justSpooled : 0);
        if (!batch.bytes.empty()) {
            if (postScript) {
                postScript_.insert(postScript_.end(), batch.bytes.begin(), batch.bytes.end());
            } else {
                printer_.queueBytes(batch.bytes.data(), batch.bytes.size());
                if (printer_.tracing())
                    printer_.traceEvent("card delivered %zu byte%s (queue now %zu)",
                                        batch.bytes.size(), batch.bytes.size() == 1 ? "" : "s",
                                        printer_.pendingBytes());
            }
        }
        // No source (unplugged, the tap off) or the PostScript lineage (no
        // input-buffer model): release the line, or a back-pressured guest
        // spins on the ACK bit for ever.
        busy = batch.haveSource() && !postScript && backPressure() &&
               printer_.pendingBytes() > ImageWriter::kInputBufferBytes;
        const bool released = busyDriven_ && !busy;
        const auto update = cable_.setBusyLocked(mem.slotBus(), busy);
        if (update.changed && printer_.tracing())
            printer_.traceEvent("BUSY=%d — the Apple II %s (queue %zu / %zu buffer)",
                                busy ? 1 : 0,
                                busy ? "is now waiting on the printer" : "may send again",
                                printer_.pendingBytes(), ImageWriter::kInputBufferBytes);
        busyDriven_ = busy;
        if (!released) break;
    }

    // While BUSY is held, the next instant the head can take a unit is the
    // next instant the line can drop: the CPU's slice ends there.
    uint64_t at = kNoEvent;
    if (busyDriven_) {
        const uint64_t ahead = printer_.cyclesUntilNextUnit();
        if (ahead != ImageWriter::kNoUnit) at = now + std::max<uint64_t>(ahead, 1);
    }
    eventAt_.store(at, std::memory_order_release);
}

} // namespace pom2
