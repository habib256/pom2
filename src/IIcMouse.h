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
    // The IOU steps the quadrature once per SCANLINE, a beam-time event: 65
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
    void saveIicMouseState(std::vector<uint8_t>& out) const override { appendSnapshotState(out); }
    bool loadIicMouseState(const uint8_t* data, size_t n) override;
    bool validateIicMouseState(const uint8_t* data, size_t n) const override;
    bool hostDrained() const { return countX_ == 0 && countY_ == 0; }
    /// Every queued edge emitted AND serviced: no axis latch still waits for
    /// the ROM's IRQ handler, so the screen-hole position is final. The
    /// absolute cursor sync pushes its next correction only from here.
    /// A latch left set with the line released (acknowledged at $C015/$C017
    /// with no $C048, see step()) waits on no handler, so it counts as done.
    bool settled() const
    {
        return hostDrained() && (!(xIrq_ || yIrq_) || !slotIrqAsserted());
    }
private:
    int firmwareSlot_ = 4; // //c+ moves the firmware entry table/screen holes to port 7
    void step();
    bool enabled_ = false, xEdge_ = false, yEdge_ = false;
    bool x0_ = false, y0_ = false, x1_ = false, y1_ = false;
    bool xIrq_ = false, yIrq_ = false;
    bool button_ = false;
    uint8_t hostX_ = 0, hostY_ = 0;
    int countX_ = 0, countY_ = 0, phase_ = 0;
    // Scanlines a latch has sat with the line released (see step()).
    static constexpr int kStaleLatchLines = 4;
    int releasedFor_ = 0;
    pom2::SlotBusClock busClock_;   // CPU cycles -> unaccelerated bus ticks (beam time)
};
