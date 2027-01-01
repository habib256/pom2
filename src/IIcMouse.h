// POM2 — GPL-3.0-or-later
#pragma once
#include "SlotBusClock.h"
#include "SlotPeripheral.h"

// Motherboard IOU mouse circuit. Slot 4 is only its lifecycle/IRQ/snapshot
// owner in POM2; this device supplies NO slot ROM and NO card PIA/MCU.
class IIcMouse final : public SlotPeripheral {
public:
    explicit IIcMouse(int firmwareSlot = 4) : firmwareSlot_(firmwareSlot) {}
    int getSlot() const { return firmwareSlot_; }
    std::string_view name() const override { return "Apple //c IOU mouse"; }
    uint8_t deviceSelectRead(uint8_t) override { return openBus(); }
    void setHostMouse(uint8_t x, uint8_t y, bool button);
    bool takesHostMouse() const override { return true; }
    void routeHostMouse(uint8_t x, uint8_t y, bool button) override { setHostMouse(x, y, button); }
    /// The running counters the last setHostMouse set (any feeder's).
    uint8_t hostCounterX() const { return hostX_; }
    uint8_t hostCounterY() const { return hostY_; }
    bool sdkHostButton() const { return button_; }
    void restoreSdkInput(uint8_t x, uint8_t y, bool button) {
        hostX_ = x;
        hostY_ = y;
        button_ = button;
    }
    /// The host side only: queued edges (countX_/countY_) are machine state.
    void seedHostMouse(uint8_t x, uint8_t y, bool button) override { restoreSdkInput(x, y, button); }
    bool iicMouseAccess(uint8_t low, bool write, bool ioudis,
                        uint8_t bus, uint8_t& out) override;
    void advanceCycles(int cycles) override;
    // The model steps the quadrature once per SCANLINE ([D] MAME, see IIcMouse.cpp), a beam-time event: 65
    // ticks of the unaccelerated bus clock, not 65 CPU cycles. advanceCycles
    // gets CPU cycles, which the //c Plus's built-in 4x makes ~3.9 times as
    // many per line. Same divider and the same fan-out order as MouseCard:
    // the paced clock, then the machine's (which wins), then the standard's.
    void setCpuClock(double hz) override { busClock_.setCpuClock(hz); }
    void setMachineCpuClock(double hz) override { busClock_.setCpuClock(hz); }
    void setStandardClock(double hz) override { busClock_.setBusClock(hz); }
    double busClockFraction() const override { return busClock_.fraction(); }
    void setBusClockFraction(double f) override { busClock_.setFraction(f); }
    void onReset() override;
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, size_t n) override;
    /// A replay's check (SlotPeripheral.h): the blob LESS the two queued
    /// edge counts. Everything else — the enables, the edge selects, the
    /// X0/Y0/X1/Y1 lines, the latches a program reads at $C015/$C017/$C066/
    /// $C067, the scanline phase — moves in machine time from the counts a
    /// frame restores. The counts themselves do not: setHostMouse banks the
    /// host's motion straight into them, while the machine stands stopped
    /// too, so the present can hold motion no run made.
    void appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        std::vector<uint8_t> blob;
        appendSnapshotState(blob);
        // 'IOU1', 11 flag bytes, then countX_/countY_ (4 bytes), then the tail.
        constexpr std::size_t kCounts = 4 + 11;
        out.insert(out.end(), blob.begin(), blob.begin() + kCounts);
        out.insert(out.end(), blob.begin() + kCounts + 4, blob.end());
    }
    /// The host pointer and button as a frame found them: $C063 reads the
    /// button live, and the next setHostMouse banks motion from hostX_/hostY_.
    /// Then the queued edge counts (int16 each): the frame's blob holds them
    /// too, and for a frame captured as the machine ran the two agree. Not
    /// for the frame the present reuses (EmulationController::capturePresent,
    /// a stop on a frame's stamp): its input is taken again at the verb, the
    /// motion banked since the stop included, and an abandoned replay that
    /// restored it from the blob alone would drop that motion, leaving the
    /// guest cursor behind the host's for good while the pointer is captured.
    void appendReplayInput(std::vector<uint8_t>& out) const override
    {
        out.push_back(hostX_); out.push_back(hostY_); out.push_back(button_ ? 1 : 0);
        for (const int c : {countX_, countY_}) {
            out.push_back(static_cast<uint8_t>(c & 0xFF));
            out.push_back(static_cast<uint8_t>((c >> 8) & 0xFF));
        }
    }
    void loadReplayInput(const uint8_t* data, std::size_t len) override
    {
        if (!data || len != 7 || data[2] > 1) return;
        restoreSdkInput(data[0], data[1], data[2] != 0);
        countX_ = static_cast<int16_t>(data[3] | (data[4] << 8));
        countY_ = static_cast<int16_t>(data[5] | (data[6] << 8));
    }
    /// The host side only: motion this device banks goes straight into the
    /// queued edge counts, which are machine state.
    bool hostMouseStandsAt(uint8_t x, uint8_t y, bool button) const override
    {
        return hostX_ == x && hostY_ == y && button_ == button;
    }
    void saveIicMouseState(std::vector<uint8_t>& out) const override { appendSnapshotState(out); }
    bool loadIicMouseState(const uint8_t* data, size_t n) override;
    bool validateIicMouseState(const uint8_t* data, size_t n) const override;
    bool hostDrained() const { return countX_ == 0 && countY_ == 0; }
    /// Every queued edge emitted AND serviced: no axis latch still waits for
    /// the ROM's IRQ handler, so the screen-hole position is final. The
    /// absolute cursor sync pushes its next correction only from here.
    /// A flag read at $C015/$C017 and never cleared at $C048 (see step())
    /// waits on no handler, so it counts as done.
    bool settled() const
    {
        return hostDrained() && (!(xIrq_ || yIrq_) || flagRead_);
    }
private:
    int firmwareSlot_ = 4; // //c+ moves the firmware entry table/screen holes to port 7
    void step();
    bool enabled_ = false, xEdge_ = false, yEdge_ = false;
    bool x0_ = false, y0_ = false, x1_ = false, y1_ = false;
    bool xIrq_ = false, yIrq_ = false;
    bool flagRead_ = false;   // $C015/$C017 read since the last edge latched
    bool button_ = false;
    uint8_t hostX_ = 0, hostY_ = 0;
    int countX_ = 0, countY_ = 0, phase_ = 0;
    // Scanlines a latch has sat after its flag was read (see step()).
    static constexpr int kStaleLatchLines = 4;
    int releasedFor_ = 0;
    pom2::SlotBusClock busClock_;   // CPU cycles -> unaccelerated bus ticks (beam time)
};
