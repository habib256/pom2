// SPDX-License-Identifier: GPL-3.0-or-later
#include "Pom2ScreenInspector.h"
#include "Apple2Display.h"
#include "EmulationController.h"
#include "FetchedPagesFile.h"
#include "M6502.h"
#include "Pom2Theme.h"
#include "ResourcePaths.h"
#include "Utf8Path.h"
#include <ctime>
#include <memory>
#include <mutex>

namespace pom2 {
namespace {
const char* switchText(Memory::VideoEventKind kind, bool on)
{
    using K = Memory::VideoEventKind;
    switch (kind) {
        case K::TextMode:    return on ? "TEXT" : "GRAPHICS";
        case K::MixedMode:   return on ? "MIXED on" : "MIXED off";
        case K::Page2:       return on ? "PAGE2" : "PAGE1";
        case K::HiRes:       return on ? "HIRES" : "LORES";
        case K::EightyCol:   return on ? "80COL on" : "80COL off";
        case K::Dhgr:        return on ? "DHGR on" : "DHGR off";
        case K::An3:         return on ? "AN3 on" : "AN3 off";
        case K::EightyStore: return on ? "80STORE on" : "80STORE off";
        case K::AltChar:     return on ? "ALTCHAR on" : "ALTCHAR off";
        case K::An2:         return on ? "AN2 on" : "AN2 off";
        case K::Cut:         return nullptr;
    }
    return nullptr;
}

std::string timeStamp()
{
    char stamp[32];
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
    return stamp;
}

}

void Pom2ScreenInspector::capture(std::vector<uint32_t>& pixels)
{
    mono = monoFont();
    running = ctrl.getMode() == EmulationController::Mode::Running;
    {
        auto st = ctrl.lockState();
        std::lock_guard<std::mutex> demod(display.demodMutex());   // state → demod
        Memory& mem = st.memory();
        frame    = mem.displayFrame(true);
        beam     = beamPositionAt(mem.videoNow(), mem.videoStandard());
        standard = mem.videoStandard();
        frameLines = pom2VideoTiming(standard).scanlinesPerFrame;
        beamView = mem.beamView();
        beamComposite = mem.beamViewActive();
        w = display.width();
        h = display.height();
        cardPicture = display.showingCardPicture();
        burst = display.burstReport();
        const uint32_t* src = display.pixels();
        pixels.assign(src, src + static_cast<std::size_t>(w) * static_cast<std::size_t>(h));
    }
    const auto pack = [](const Memory::DisplayState& s) -> State {
        return {s.textMode, s.mixedMode, s.hiRes, s.page2, s.eightyCol, s.dhgr, s.eightyStore};
    };
    auto state = frame.start;
    initial = pack(state);
    edges.clear();
    for (const auto& e : frame.events) {
        if (e.kind == Memory::VideoEventKind::Cut) continue;
        Memory::foldVideoEvent(state, e.kind, e.value);
        edges.push_back({int(e.emuCycle % (65 * frameLines)), pack(state),
            e.pc == Memory::VideoEvent::kComposite ? nullptr : switchText(e.kind, e.value)});
    }
}

ScreenInspectorHost::State Pom2ScreenInspector::at(int y, int column) const
{
    const auto s = frame.at(y, column);
    return {s.textMode, s.mixedMode, s.hiRes, s.page2, s.eightyCol, s.dhgr, s.eightyStore};
}

void Pom2ScreenInspector::setBeamView(bool enabled)
{
    auto st = ctrl.lockState();
    st.memory().setBeamView(enabled);
}

void Pom2ScreenInspector::runToBeam(int line, int column)
{
    ctrl.debugRunToBeam(line, column);
}

uint8_t Pom2ScreenInspector::fetchedByte(int y, uint16_t address, bool aux)
{
    auto st = ctrl.lockState();
    return st.memory().fetchedVideoByte(y, address, aux);
}

std::string Pom2ScreenInspector::savePages()
{
    auto pages = std::make_unique<Memory::FetchedPages>();
    {
        auto st = ctrl.lockState();
        st.memory().captureFetchedPages(*pages);
    }
    // File work with the lock released (CLAUDE.md: never across I/O).
    const std::filesystem::path dir = userDataDir() / "screenshots";
    const std::string base = "SCREEN-" + timeStamp();
    std::string error;
    const auto written = saveFetchedPages(*pages, dir, base, error);
    return !error.empty() ? "Save failed: " + error
                             : "Saved " + std::to_string(written.size()) + " page(s) as " +
                               base + "-* in " + pom2::utf8(dir);
}

std::vector<ScreenInspectorHost::Switch> Pom2ScreenInspector::switches(std::vector<uint8_t>& code, Cpu6502Set& isa)
{
    std::vector<Switch> thrown;
    {
        // 80COL as it stood at each event decides AN3's column.
        Memory::DisplayState state = frame.start;
        for (const Memory::VideoEvent& e : frame.events) {
            // Not the display's band cuts, and not the beam view's seam
            // between its two frames: neither is a switch a program threw.
            if (switchText(e.kind, e.value) && e.pc != Memory::VideoEvent::kComposite)
                thrown.push_back({e.pc, int((e.emuCycle / 65) % frameLines), int(e.emuCycle % 65),
                                  Apple2Display::eventByteColumn(e, standard, state.eightyCol),
                                  switchText(e.kind, e.value)});
            Memory::foldVideoEvent(state, e.kind, e.value);
        }
    }
    // The bytes of each throwing instruction, as memory holds them NOW
    // (a program that rewrites itself may have moved on since).

    if (!thrown.empty()) {
        if (code.size() != 0x10000) code.assign(0x10000, 0);
        auto st = ctrl.lockState();
        isa = st.cpu().instructionSet();
        for (const Switch& t : thrown) {
            if (t.pc < 0) continue;
            for (int b = 0; b < 3; ++b) {
                const uint16_t a = static_cast<uint16_t>(t.pc + b);
                code[a] = st.memory().peekCpuView(a);
            }
        }
    }
    return thrown;
}
}
