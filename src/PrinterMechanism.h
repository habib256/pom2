// POM2 Apple II Emulator — GPL-3.0-or-later
// Copyright (C) 2026 VERHILLE Arnaud
//
// PrinterMechanism — the ImageWriter's carriage and platen, run on the
// MACHINE's time (owner's ruling, 2026-11-30: "the printer is a peripheral of
// the machine — it prints k times faster at xk, slows in slow motion, stops
// while the machine is paused, and is unchanged by an accelerator").
//
// Until then the UI's frame loop ticked the ImageWriter by ImGui's DeltaTime
// ("the guest can be paused, turbo'd or rewound — the paper still moves at
// 250 cps"). The paper is not all the guest sees: with the real handshake on
// (`imagewriter_backpressure`) the printer's full input buffer holds the
// Grappler+'s ACK and the PIC's / 1981 Grappler's BUSY, and a program polling
// them saw the printer drain twice as fast in its own time at x2, or freeze
// while the machine ran under a paused UI. And a printer driven from the
// GUI's frame had no time at all without a GUI.
//
// Here the mechanism is a MachineTimeDevice (MachineTimeDevice.h): the CPU
// thread advances it from every slice, by the BEAM's cycles (the crystal:
// `Memory::videoNow`, which neither the speed menu nor an accelerator moves),
// with `ImageWriter::advance` — associative, so where a tick was cut changes
// nothing. A strobe on a back-pressured card hands its byte over at that
// instant (SlotBus::syncPrinter). While BUSY is held the slices end on the
// beam cycle where the head can take its next unit, so BUSY drops — and the
// Grappler+'s /ACK interrupt fires — at the same emulated instant at x1, x2
// or 0.1 %.
//
// Threads: the CPU thread (with `stateMutex`) and the UI (paper, settings,
// the panel, the archive) share the ImageWriter through `lock()`. Order is
// stateMutex -> this lock, never the reverse: the UI must not take the
// machine's lock while it holds this one. A slice end that finds the UI
// holding it skips the catch-up (the next one does it exactly); a strobe or a
// due BUSY edge waits for it.
//
// What is not here: the paper's history and the PostScript interpreter
// (file work, on the UI thread: MainWindow::pumpImageWriter / pumpPostScript).
// The LaserWriter's PostScript lineage gets the bytes the cable delivered
// through `takePostScript`. Nothing is in a session: the host side of the
// cable never is (a byte the PRINTER CARD still holds refuses the capture).

#ifndef POM2_PRINTER_MECHANISM_H
#define POM2_PRINTER_MECHANISM_H

#include "ImageWriterSerialLink.h"
#include "MachineTimeDevice.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

class PrinterSoundSink;

namespace pom2 {

class ImageWriter;
class PrinterCoordinator;

class PrinterMechanism final : public MachineTimeDevice
{
public:
    PrinterMechanism(ImageWriter& printer, PrinterCoordinator& cable);

    /// The UI's hold on the printer: every touch of the ImageWriter from
    /// outside the CPU thread is made under it. Never take the machine's
    /// lock while holding this.
    std::unique_lock<std::mutex> lock() { return std::unique_lock<std::mutex>(mtx_); }

    /// The real handshake (`imagewriter_backpressure`): a full input buffer
    /// holds the cable's BUSY / ACK. Off, the printer takes every byte.
    void setBackPressure(bool on) { backPressure_.store(on, std::memory_order_relaxed); }
    bool backPressure() const { return backPressure_.load(std::memory_order_relaxed); }
    /// The noise's sink, for the speed menu's pacing (setHostPacing).
    /// A sink plugged after the last setHostPacing gets that pacing too.
    void setSound(PrinterSoundSink* sound);

    /// Bytes the cable delivered to the LaserWriter's PostScript lineage
    /// since the last call. Under `lock()`.
    std::vector<uint8_t> takePostScript();
    /// The machine's seconds this mechanism has been advanced through (no
    /// pause, no breakpoint, the speed menu's pace). Under `lock()`.
    double machineSeconds() const { return machineSeconds_; }

    /// Bytes a HOST action prints (the palette's Print screen, `printer.dumpscreen`): queued at the
    /// machine's now, as a card's would be. The caller holds the machine's
    /// lock and not `lock()`.
    void queueHostBytes(Memory& mem, const uint8_t* data, std::size_t n);

    // ── MachineTimeDevice (CPU thread, stateMutex held) ─────────────────
    uint64_t beamUntilNextEvent(uint64_t beamNow) override;
    void advanceTo(Memory& mem, bool due) override;
    void onCardAccess(Memory& mem, int newBytes) override;
    void setHostPacing(double k) override;

private:
    std::atomic<double> pacing_{1.0};   ///< the last setHostPacing, for a later setSound
    /// Catch the mechanism up to the machine's now, take what the cable
    /// spooled, drive BUSY, and note when it can next change. `justSpooled`:
    /// bytes the current access put in the spool, which a first drain of a
    /// new source must print rather than adopt as old backlog. `mtx_` held.
    void advanceLocked(Memory& mem, int justSpooled = 0);

    ImageWriter&        printer_;
    PrinterCoordinator& cable_;
    std::mutex          mtx_;
    std::atomic<bool>   backPressure_{false};
    std::atomic<PrinterSoundSink*> sound_{nullptr};
    bool     busyDriven_ = false;       // the BUSY level last put on the cable
    /// The serial cable's way back — DTR, XON/XOFF, the `ESC ?` answer —
    /// when the source is a Super Serial Card or the //c printer port.
    ImageWriterSerialLink link_;
    bool     haveLast_   = false;
    double   machineSeconds_ = 0.0;
    uint64_t lastBeam_   = 0;           // the beam cycle the mechanism is at
    /// The beam cycle at which the head can next take a unit while BUSY is
    /// held, else kNoEvent. Read by the CPU thread without `mtx_`.
    std::atomic<uint64_t> eventAt_{kNoEvent};
    std::vector<uint8_t> postScript_;
};

} // namespace pom2

#endif // POM2_PRINTER_MECHANISM_H
