// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "screeninspector/ScreenInspectorHost.h"
#include "Memory.h"
class Apple2Display;
class EmulationController;
namespace pom2 {
class Pom2ScreenInspector final : public ScreenInspectorHost {
public:
    Pom2ScreenInspector(EmulationController& controller, Apple2Display& screen)
        : ctrl(controller), display(screen) {}
    void capture(std::vector<uint32_t>& pixels) override;
    State at(int y, int column) const override;
    bool splitInside(int y) const override { return frame.splitInside(y); }
    std::array<bool,40> splitColumns(int y) const override { return frame.splitColumns(y); }
    void setBeamView(bool enabled) override;
    void runToBeam(int line, int column) override;
    uint8_t fetchedByte(int y, uint16_t address, bool aux) override;
    std::string savePages() override;
    std::vector<Switch> switches(std::vector<uint8_t>& code, Cpu6502Set& isa) override;
private:
    EmulationController& ctrl;
    Apple2Display& display;
    Memory::DisplayFrame frame;
    VideoStandard standard = VideoStandard::NTSC;
};
}
