// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "BeamPosition.h"
#include "BurstMonitor.h"
#include "Opcode6502.h"
#include <array>
#include <string>
#include <vector>
struct ImFont;

namespace pom2 {
// Valid for one draw. at() and split queries operate on the captured frame.
struct ScreenInspectorHost {
    struct State { bool textMode, mixedMode, hiRes, page2, eightyCol, dhgr, eightyStore; };
    struct Switch { int pc, scanline, h, from; const char* label; };
    // Raw latch transitions at the bus cycle, before painter delays.
    struct Edge { int cycle; State state; const char* label; };
    State initial{};
    std::vector<Edge> edges;
    BeamPosition beam{};
    BurstReport burst;
    int w = 0, h = 0, frameLines = 262;
    bool running = false, cardPicture = false, beamView = false, beamComposite = false;
    ImFont* mono = nullptr;

    virtual ~ScreenInspectorHost() = default;
    virtual void capture(std::vector<uint32_t>& pixels) = 0;
    virtual State at(int y, int column) const = 0;
    virtual bool splitInside(int y) const = 0;
    virtual std::array<bool,40> splitColumns(int y) const = 0;
    virtual void setBeamView(bool enabled) = 0;
    virtual void runToBeam(int line, int column) = 0;
    virtual uint8_t fetchedByte(int y, uint16_t address, bool aux) = 0;
    virtual std::string savePages() = 0;
    virtual std::vector<Switch> switches(std::vector<uint8_t>& code, Cpu6502Set& isa) = 0;
};
}
