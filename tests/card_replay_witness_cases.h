// POM2 Apple II Emulator
// Copyright (C) 2026 VERHILLE Arnaud
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

// card_replay_witness_cases — included by card_snapshot_contract_test.cpp.
//
// The out-of-sight cases there show that a card's replay witness REFUSES a
// replay that stored something else. Their "same answer" half lands, but on
// a card standing still: it cannot catch the worse error, a witness that
// refuses an EXACT replay because the restore is not exact where the card
// is busy. These run the cards the way programs do, through the
// controller's Step Back and Run Back, at both video standards:
//   * a 6522 T1 free-running interrupt (Mockingboard, Phasor, Echo+) whose
//     handler reads the counter, across every frame the replay crosses;
//   * an SSI263 phoneme whose rate is re-timed twice inside one period with
//     a frame between the writes (the rate anchors: bug hunt 2026-12-02);
//   * the three mice with the host pointer moved and the button pressed
//     while running, then moved and released while stopped: the replay must
//     poll the frame's input (appendReplayInput) and land, the landing must
//     hand the mice the LIVE pointer and button back, and the next Step
//     Back must land too. The MAME card runs its 68705 from roms/ when the
//     two dumps are there (skipped, and said so, otherwise).
#pragma once

#include "Block512Backing.h"
#include "CpuClock.h"
#include "Disk35Image.h"
#include "Debugger.h"
#include "EchoPlusCard.h"
#include "EchoPlusTMS5220Card.h"
#include "EmulationController.h"
#include "IIcMouse.h"
#include "Memory.h"
#include "Mockingboard.h"
#include "MouseCard.h"
#include "MouseCardAppleWin.h"
#include "NetworkBackend.h"
#include "PhasorCard.h"
#include "UthernetCard.h"
#include "UthernetIICard.h"
#include "SlotPeripheral.h"

#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string_view>
#include <vector>

namespace replaycases {

using namespace pom2;
using Mode = EmulationController::Mode;

inline void writeProgram(Memory& mem, uint16_t at, const std::vector<uint8_t>& bytes)
{
    for (std::size_t i = 0; i < bytes.size(); ++i)
        mem.memWrite(static_cast<uint16_t>(at + i), bytes[i]);
}

inline const char* standardName(VideoStandard s) { return s == VideoStandard::PAL ? "PAL" : "NTSC"; }

// Stops the running machine on `pc`, `ignore` passes into the next frame.
inline void stopOn(EmulationController& ctl, uint16_t pc, unsigned ignore)
{
    {
        auto st = ctl.lockState();
        ctl.debugger().clearBreakpoints();
        ctl.debugger().addBreakpoint(pc);
        Debugger::Gate gate; gate.ignore = ignore;
        ctl.debugger().setBreakpointGate({pc, {}}, gate);
        ctl.syncDebugHook();
    }
    for (int i = 0; i < 4 && ctl.getMode() != Mode::Stopped; ++i) ctl.tickFrame();
    assert(ctl.getMode() == Mode::Stopped && "the breakpoint was not reached");
}

enum class TimerCard { Mockingboard, Phasor, EchoTms };

// The 6522's T1 free-running every 1001 cycles, its interrupt enabled. The
// handler ($0400) reads T1CL — which clears the flag — keeps what it read
// and counts itself on $11/$13, so a replay whose timer phase drifted by one cycle stores another
// byte. LC RAM holds the IRQ vector.
inline void goBackWithTimerInterrupts(TimerCard which, VideoStandard standard)
{
    const char* what = which == TimerCard::Mockingboard ? "Mockingboard"
                     : which == TimerCard::Phasor       ? "Phasor" : "Echo+ (TMS5220)";
    EmulationController ctl;
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        if (which == TimerCard::Mockingboard) {
            auto card = std::make_unique<MockingboardCard>(4);
            card->setCpu(&st.cpu());
            mem.slotBus().plug(4, std::move(card));
        } else if (which == TimerCard::Phasor) {
            auto card = std::make_unique<PhasorCard>(4);
            card->setCpu(&st.cpu());
            mem.slotBus().plug(4, std::move(card));
        } else {
            auto card = std::make_unique<EchoPlusTMS5220Card>(4);
            card->setCpu(&st.cpu());
            mem.slotBus().plug(4, std::move(card));
        }
        writeProgram(mem, 0x0800, {0xA9,0x40, 0x8D,0x0B,0xC4,      // ACR: T1 free-running
                                   0xA9,0xC0, 0x8D,0x0E,0xC4,      // IER: T1
                                   0xA9,0xE7, 0x8D,0x04,0xC4,      // T1 latch $03E7
                                   0xA9,0x03, 0x8D,0x05,0xC4,      // T1CH: go
                                   0x58,                           // CLI
                                   0xE6,0x10, 0x4C,0x15,0x08});    // $0815 INC $10 / JMP $0815
        writeProgram(mem, 0x0400, {0xAD,0x04,0xC4, 0x85,0x12, 0xE6,0x11, 0xD0,0x02, 0xE6,0x13, 0x40});
        (void)mem.memRead(0xC08B); (void)mem.memRead(0xC08B);     // LC RAM, for the vector
        mem.memWrite(0xFFFE, 0x00); mem.memWrite(0xFFFF, 0x04);
        st.cpu().setStatusRegister(0x24);
        st.cpu().setProgramCounter(0x0800);
    }
    ctl.setVideoStandard(standard);
    ctl.rewind().setEnabled(true);
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 4; ++i) ctl.tickFrame();
    stopOn(ctl, 0x0815, 30);
    {
        auto st = ctl.lockState();
        assert((st.memory().peekCpuView(0x0011) | st.memory().peekCpuView(0x0013)) != 0 &&
               "no interrupt was taken");
    }
    for (int i = 0; i < 3; ++i) {
        if (!ctl.debugStepBack()) {
            std::fprintf(stderr, "%s (%s): an exact replay across T1 interrupts was refused\n",
                         what, standardName(standard));
            assert(false);
        }
    }
    // Run Back checks every frame it crosses against the next frame as a
    // restore leaves it: the restore itself must be exact.
    ctl.setRunBackBudget(std::chrono::hours(1));
    if (!ctl.debugRunBack()) {
        std::fprintf(stderr, "%s (%s): Run Back across T1 interrupts was refused\n", what, standardName(standard));
        assert(false);
    }
    std::printf("[P6] %s, %s, T1 interrupts across the frames: Step Back and Run Back land\n",
                what, standardName(standard));
}

// The scenario of the 2026-12-02 hunt: a phoneme starts, RATEINF is written
// (the period re-timed: anchors set), a frame goes by, RATEINF again. The
// anchors were not in the snapshot, so the restored chip re-cut the period
// another way, and the SSI263 witness refused an exact replay. `base`: the
// chip's registers ($C400 on the Cricket / Echo, $C440 on a Sound II).
inline bool ssiRateTwice(bool soundII, VideoStandard standard, uint8_t secondRate, uint8_t delayY,
                         uint8_t pad, bool& could)
{
    EmulationController ctl;
    const uint8_t base = soundII ? 0x40 : 0x00;
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        std::vector<uint8_t> p = {
            0xA0,0x30, 0xA2,0x00, 0xCA, 0xD0,0xFD, 0x88, 0xD0,0xFA,          // ~3.6 frames
            0xA2,pad, 0xCA, 0xD0,0xFD, 0xA2,pad, 0xCA, 0xD0,0xFD, 0xA2,pad, 0xCA, 0xD0,0xFD,
            0xA9,0x80, 0x8D,uint8_t(base + 3),0xC4,                          // CTTRAMP: power down
            0xA9,0x00, 0x8D,uint8_t(base + 0),0xC4,                          // DURPHON 0
            0xA9,0x00, 0x8D,uint8_t(base + 2),0xC4,                          // RATEINF rate 0
            0xA9,0x00, 0x8D,uint8_t(base + 3),0xC4,                          // CTL H->L: the phoneme starts
            0xA9,0x50, 0x8D,uint8_t(base + 2),0xC4,                          // RATEINF: first re-timing
            0xA0,delayY, 0xA2,0x00, 0xCA, 0xD0,0xFD, 0x88, 0xD0,0xFA,        // ~2.4 frames
            0xA9,secondRate, 0x8D,uint8_t(base + 2),0xC4,                    // RATEINF again
            0x4C,0x00,0x09 };
        writeProgram(mem, 0x0800, p);
        writeProgram(mem, 0x0900, {0xE6,0x11, 0x4C,0x00,0x09});
        st.cpu().setStatusRegister(0x24);
        st.cpu().setProgramCounter(0x0800);
        if (soundII) {
            auto card = std::make_unique<MockingboardCard>(4, MockingboardCard::Variant::SoundII);
            card->setCpu(&st.cpu());
            mem.slotBus().plug(4, std::move(card));
        } else {
            auto card = std::make_unique<EchoPlusCard>(4);
            card->setCpu(&st.cpu());
            mem.slotBus().plug(4, std::move(card));
        }
        ctl.debugger().addBreakpoint(0x0902);
        Debugger::Gate gate; gate.ignore = 3;
        ctl.debugger().setBreakpointGate({0x0902, {}}, gate);
        ctl.syncDebugHook();
    }
    ctl.setVideoStandard(standard);
    ctl.rewind().setEnabled(true);
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 20 && ctl.getMode() != Mode::Stopped; ++i) ctl.tickFrame();
    assert(ctl.getMode() == Mode::Stopped);
    { auto st = ctl.lockState(); could = ctl.debugCanStepBack(); }
    return !could || ctl.debugStepBack();
}

inline void goBackOverSsiRateAnchors()
{
    for (const bool soundII : {false, true})
        for (const VideoStandard standard : {VideoStandard::NTSC, VideoStandard::PAL}) {
            int tried = 0;
            for (const uint8_t pad : {uint8_t(237), uint8_t(241), uint8_t(245)})
                for (const uint8_t y : {uint8_t(2), uint8_t(3)})
                    for (const uint8_t rate : {uint8_t(0x50), uint8_t(0xA0)}) {
                        bool could = false;
                        if (!ssiRateTwice(soundII, standard, rate, y, pad, could)) {
                            std::fprintf(stderr, "%s (%s) rate $%02X delay %u pad %u: an exact replay "
                                         "was refused\n", soundII ? "Sound II" : "Cricket / Echo",
                                         standardName(standard), rate, y, pad);
                            assert(false);
                        }
                        tried += could ? 1 : 0;
                    }
            assert(tried > 0 && "no placement left the way back open");
            std::printf("[P6] %s (%s): an SSI263 re-timed twice in a phoneme, %d placements: "
                        "Step Back lands\n", soundII ? "Sound II" : "Cricket / Echo",
                        standardName(standard), tried);
        }
}

enum class MouseKind { Mame, AppleWin, IIcIou };

// The host side of the mouse is moved and pressed while the machine runs,
// moved again and released while it stands still. The replay must poll the
// frame's input and land; the landing must hand the card the LIVE pointer
// and button back (a release made while stopped was undone, and a drag went
// on); the next Step Back must land too.
inline void goBackWithTheMouse(MouseKind kind, VideoStandard standard)
{
    const char* what = kind == MouseKind::Mame ? "Mouse Interface (68705)"
                     : kind == MouseKind::AppleWin ? "Mouse (AppleWin)" : "//c IOU mouse";
    EmulationController ctl;
    SlotPeripheral* card = nullptr;
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        std::unique_ptr<SlotPeripheral> owned;
        if (kind == MouseKind::Mame) {
            auto m = std::make_unique<MouseCard>(4);
            if (!m->loadRoms("roms/mouse_341-0270-c.bin", "roms/mouse_341-0269.bin")) {
                std::printf("[P6] %s (%s): SKIPPED, roms/mouse_341-0270-c.bin + "
                            "roms/mouse_341-0269.bin absent\n", what, standardName(standard));
                return;
            }
            owned = std::move(m);
        } else if (kind == MouseKind::AppleWin) {
            auto m = std::make_unique<MouseCardAppleWin>(4);
            (void)m->loadRom("roms/mouse_341-0270-c.bin");   // the HLE answers without it
            owned = std::move(m);
        } else {
            owned = std::make_unique<IIcMouse>(4);
        }
        card = owned.get();
        mem.slotBus().plug(4, std::move(owned));
        writeProgram(mem, 0x0800, {0xE6,0x11, 0x4C,0x00,0x08});
        st.cpu().setStatusRegister(0x24);
        st.cpu().setProgramCounter(0x0800);
    }
    ctl.setVideoStandard(standard);
    ctl.rewind().setEnabled(true);
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 2; ++i) ctl.tickFrame();
    { auto st = ctl.lockState(); (void)ctl.routeHostMouseLocked(20, 30, true); }    // moved, pressed
    for (int i = 0; i < 4; ++i) ctl.tickFrame();
    stopOn(ctl, 0x0802, 30);
    { auto st = ctl.lockState(); (void)ctl.routeHostMouseLocked(60, 90, false); }   // moved, released: stopped
    for (int i = 0; i < 2; ++i) {
        if (!ctl.debugStepBack()) {
            std::fprintf(stderr, "%s (%s): Step Back #%d was refused\n", what, standardName(standard), i + 1);
            assert(false);
        }
        auto st = ctl.lockState();
        if (!card->hostMouseStandsAt(60, 90, false)) {
            std::fprintf(stderr, "%s (%s): after landing the card does not hold the live pointer "
                         "and button\n", what, standardName(standard));
            assert(false);
        }
    }
    // Two instructions from the landing — the poll applies the live button —
    // then back again: the frame the step captured carries the input as the
    // landing re-seated it (a seed's pending button included), so this
    // replay arrives where the steps did.
    ctl.requestStep(2);
    ctl.tickFrame();
    if (!ctl.debugStepBack()) {
        std::fprintf(stderr, "%s (%s): Step Back after stepping on from a landing was refused\n",
                     what, standardName(standard));
        assert(false);
    }
    std::printf("[P6] %s, %s: pointer moved and button released while stopped: Step Back lands "
                "twice, the live pointer handed back, and again after two steps\n",
                what, standardName(standard));
}

// A replay must not touch the host (HostIoEpoch.h, HostReplayMute): the two
// NICs poll their backend while the machine runs, and a Step Back replays
// thousands of cycles — polled then, a reply that had arrived while the
// machine stood still went into a chip the restore after it threw away.
// The backend counts every call; the verb must make none.
struct CountingBackend final : NetworkBackend {
    int calls = 0;
    bool isValid() const override { return true; }
    std::string_view name() const override { return "counting test backend"; }
    void transmit(const uint8_t*, int) override { ++calls; }
    int receive(uint8_t*, int) override { ++calls; return 0; }
    void poll() override { ++calls; }
};

inline void goBackWithoutTouchingTheNetwork(bool uthernet2)
{
    const char* what = uthernet2 ? "Uthernet II" : "Uthernet I";
    EmulationController ctl;
    CountingBackend* backend = nullptr;
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        auto owned = std::make_unique<CountingBackend>();
        backend = owned.get();
        if (uthernet2) {
            auto card = std::make_unique<UthernetIICard>(4);
            card->setBackend(std::move(owned));
            mem.slotBus().plug(4, std::move(card));
        } else {
            auto card = std::make_unique<UthernetCard>(4);
            card->setBackend(std::move(owned));
            mem.slotBus().plug(4, std::move(card));
        }
        writeProgram(mem, 0x0800, {0xE6,0x11, 0x4C,0x00,0x08});
        st.cpu().setStatusRegister(0x24);
        st.cpu().setProgramCounter(0x0800);
    }
    ctl.rewind().setEnabled(true);
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 3; ++i) ctl.tickFrame();
    stopOn(ctl, 0x0802, 30);
    const int before = backend->calls;
    assert(before > 0 && "the running machine never polled its backend");
    if (!ctl.debugStepBack()) {
        std::fprintf(stderr, "%s: Step Back was refused\n", what);
        assert(false);
    }
    ctl.setRunBackBudget(std::chrono::hours(1));
    if (!ctl.debugRunBack()) {
        std::fprintf(stderr, "%s: Run Back was refused\n", what);
        assert(false);
    }
    if (backend->calls != before) {
        std::fprintf(stderr, "%s: the replays called the host backend %d times\n", what,
                     backend->calls - before);
        assert(false);
    }
    std::printf("[P6] %s: Step Back and Run Back replay without one call to the host backend\n", what);
}

// A raw socket (MACRAW / IPRAW) takes frames off the backend in poll(), with
// no access of the guest's. The witness leaves the RX ring out (host-fed),
// so a replay — which polls nothing — arrived on the present all the same,
// and Run Back landed on the oldest frame's RX ring: the frame staged since
// had been taken from the backend and was gone for good. A frame taken now
// counts as an exchange, a replay barrier: back stops where it arrived.
struct OneFrameBackend final : NetworkBackend {
    bool armed = false;
    bool isValid() const override { return true; }
    std::string_view name() const override { return "one-frame test backend"; }
    void transmit(const uint8_t*, int) override {}
    int receive(uint8_t* out, int cap) override
    {
        if (!armed || cap < 64) return 0;
        armed = false;
        std::memset(out, 0x5A, 64);
        std::memset(out, 0xFF, 6);                  // broadcast: MACRAW takes it
        out[12] = 0x88; out[13] = 0xB5;             // local experimental ethertype
        return 64;
    }
    void poll() override {}
};

inline void goBackWithoutDroppingARawFrame()
{
    EmulationController ctl;
    OneFrameBackend* backend = nullptr;
    UthernetIICard* card = nullptr;
    const uint16_t rsr = static_cast<uint16_t>(kW5100S0Base + kW5100SnRxRsr0);   // + 1: the low byte
    {
        auto st = ctl.lockState();
        Memory& mem = st.memory();
        auto owned = std::make_unique<OneFrameBackend>();
        backend = owned.get();
        auto c = std::make_unique<UthernetIICard>(4);
        c->setBackend(std::move(owned));
        card = c.get();
        mem.slotBus().plug(4, std::move(c));
        card->chip().writeValueAt(static_cast<uint16_t>(kW5100S0Base + kW5100SnMr), kW5100SnMrMacRaw);
        card->chip().writeValueAt(static_cast<uint16_t>(kW5100S0Base + kW5100SnCr), kW5100SnCrOpen);
        assert(card->chip().peekValueAt(static_cast<uint16_t>(kW5100S0Base + kW5100SnSr)) == kW5100SnSrMacRaw);
        writeProgram(mem, 0x0800, {0xE6,0x11, 0x4C,0x00,0x08});
        st.cpu().setStatusRegister(0x24);
        st.cpu().setProgramCounter(0x0800);
    }
    ctl.rewind().setEnabled(true);
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 3; ++i) ctl.tickFrame();
    backend->armed = true;                          // the next poll stages it
    for (int i = 0; i < 3; ++i) ctl.tickFrame();
    stopOn(ctl, 0x0802, 30);
    const auto staged = [&] {
        auto st = ctl.lockState();
        return static_cast<unsigned>(card->chip().peekValueAt(rsr) << 8 |
                                     card->chip().peekValueAt(static_cast<uint16_t>(rsr + 1)));
    };
    const unsigned before = staged();
    assert(!backend->armed && before != 0 && "the raw socket staged no frame");
    (void)ctl.debugStepBack();
    // No breakpoint left: Run Back goes as far back as the history allows.
    { auto st = ctl.lockState(); ctl.debugger().clearBreakpoints(); ctl.syncDebugHook(); }
    ctl.setRunBackBudget(std::chrono::hours(1));
    (void)ctl.debugRunBack();
    if (staged() != before) {
        std::fprintf(stderr, "Uthernet II MACRAW: going back dropped a frame the backend gave up "
                     "(Sn_RX_RSR %u -> %u)\n", before, staged());
        assert(false);
    }
    std::printf("[P6] Uthernet II MACRAW: Step Back and Run Back keep a frame taken off the host\n");
}

// A replay that leaves the original's path may write a medium the ring does
// not hold (a block image here; a 3.5" or a WOZ the same way). It is
// abandoned, but the write used to stay in the image — the abandon restores
// the machine, never the medium — and the autosave took it to the file. It
// is counted and withheld now (Block512Backing.h, replayWithholdsMediaWrite).
inline void abandonedReplayWritesNoBlock()
{
    struct BlockCard final : SlotPeripheral {
        Block512Backing disk;
        uint8_t answer = 0;                         // host-side: no snapshot holds it
        std::string_view name() const override { return "block write test"; }
        uint8_t deviceSelectRead(uint8_t) override { return answer; }
        void deviceSelectWrite(uint8_t low4, uint8_t v) override
        {
            if (low4 != 1) return;
            std::vector<uint8_t> block(Block512Backing::kBlockBytes, v);
            (void)disk.writeBlock(0, block.data());
        }
    };
    EmulationController ctl;
    BlockCard* card = nullptr;
    {
        auto st = ctl.lockState();
        auto owned = std::make_unique<BlockCard>();
        card = owned.get();
        const bool loaded = card->disk.loadFromBytes(
            std::vector<uint8_t>(8 * Block512Backing::kBlockBytes, 0), "replay test", "");
        assert(loaded && "the test image did not load");
        (void)loaded;
        st.memory().slotBus().plug(3, std::move(owned));
        // $0800 LDA $C0B0 / BEQ $0808 / STA $C0B1 (writes block 0) / $0808 INC $11 / JMP $0800
        writeProgram(st.memory(), 0x0800, {0xAD,0xB0,0xC0, 0xF0,0x03, 0x8D,0xB1,0xC0,
                                           0xE6,0x11, 0x4C,0x00,0x08});
        st.cpu().setStatusRegister(0x24);
        st.cpu().setProgramCounter(0x0800);
    }
    ctl.rewind().setEnabled(true);
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 3; ++i) ctl.tickFrame();
    stopOn(ctl, 0x0808, 30);
    { auto st = ctl.lockState(); assert(ctl.debugCanStepBack()); }
    card->answer = 0xA5;                            // the replay now reads another answer
    if (ctl.debugStepBack()) {
        std::fprintf(stderr, "block image: a replay that wrote a block was landed on\n");
        assert(false);
    }
    uint8_t block[Block512Backing::kBlockBytes];
    {
        auto st = ctl.lockState();
        const bool gotBlock = card->disk.readBlock(0, block);
        if (!gotBlock || block[0] != 0 || card->disk.hasUnsavedChanges()) {
            std::fprintf(stderr, "block image: the abandoned replay wrote block 0 ($%02X%s): "
                         "the autosave would take it to the file\n", block[0],
                         card->disk.hasUnsavedChanges() ? ", dirty" : "");
            assert(false);
        }
        assert(ctl.rewind().empty() && "the write counted: the history ends there");
    }
    std::printf("[P6] block image: a diverging replay's write is counted, abandoned, and not made\n");
    // The 3.5" leaf the same way (an 800 KB .po, never on disk: not dirtied,
    // nothing to commit).
    Disk35Image disk35;
    disk35.setWriteBackEnabled(true);               // ctest's default is protected
    const bool mounted = disk35.loadPrepared(std::vector<uint8_t>(1600 * 512, 0),
                                             "replay-test-never-written.po", false);
    assert(mounted && "the 800 KB test image did not load");
    (void)mounted;
    std::vector<uint8_t> ones(512, 0xC3), back(512, 0);
    const uint64_t epoch = mediaWriteEpoch().load();
    {
        const HostReplayMute replaying;
        (void)disk35.writeBlock(7, ones.data());
    }
    disk35.setWriteBackEnabled(false);              // whatever happened, no file is written
    const bool read35 = disk35.readBlock(7, back.data());
    if (!read35 || back[0] != 0 || disk35.hasUnsavedChanges() || mediaWriteEpoch().load() == epoch) {
        std::fprintf(stderr, "3.5\" image: a write under a replay %s\n",
                     mediaWriteEpoch().load() == epoch ? "was not counted" : "was made");
        assert(false);
    }
    std::printf("[P6] 3.5\" image: a replay's write is counted and not made\n");
}

// The //c IOU mouse banks host motion into its queued edge counts, machine
// state in the frame's blob. A stop on a frame's stamp, motion while
// stopped, then a Step Back given up: the present frame is reused and its
// input taken again — the counts with it, or the abandon put them back to
// the frame's and the guest cursor lost that motion.
inline void abandonKeepsIicMotionBankedWhileStopped()
{
    struct Diverges final : SlotPeripheral {
        bool armed = false;
        std::string_view name() const override { return "diverging test card"; }
        void deviceSelectWrite(uint8_t, uint8_t) override { if (armed) pom2::noteMediaWrite(); }
    };
    EmulationController ctl;
    IIcMouse* mouse = nullptr;
    Diverges* diverges = nullptr;
    {
        auto st = ctl.lockState();
        auto m = std::make_unique<IIcMouse>(4);
        mouse = m.get();
        st.memory().slotBus().plug(4, std::move(m));
        auto d = std::make_unique<Diverges>();
        diverges = d.get();
        st.memory().slotBus().plug(3, std::move(d));
        // $0800 INC $10 / STA $C0B0 / JMP $0800
        writeProgram(st.memory(), 0x0800, {0xE6,0x10, 0x8D,0xB0,0xC0, 0x4C,0x00,0x08});
        st.cpu().setStatusRegister(0x24);
        st.cpu().setProgramCounter(0x0800);
        (void)ctl.routeHostMouseLocked(10, 10, false);
    }
    ctl.rewind().setEnabled(true);
    ctl.setMode(Mode::Running);
    for (int i = 0; i < 4; ++i) ctl.tickFrame();
    ctl.setMode(Mode::Stopped);                     // on the tick's end: a frame's stamp
    std::vector<uint8_t> before;
    {
        auto st = ctl.lockState();
        assert(!ctl.rewind().empty() && ctl.rewind().newestCycle() == st.memory().getCycleCounter());
        (void)ctl.routeHostMouseLocked(40, 25, false);      // moved while stopped
        mouse->appendSnapshotState(before);
        assert(!mouse->hostDrained() && "no motion was banked");
        assert(ctl.debugCanStepBack());
    }
    diverges->armed = true;
    if (ctl.debugStepBack()) {
        std::fprintf(stderr, "//c IOU mouse: a replay that reached the outside was landed on\n");
        assert(false);
    }
    diverges->armed = false;
    std::vector<uint8_t> after;
    { auto st = ctl.lockState(); mouse->appendSnapshotState(after); }
    if (after != before) {
        std::fprintf(stderr, "//c IOU mouse: the abandoned Step Back dropped motion banked while stopped\n");
        assert(false);
    }
    std::printf("[P6] //c IOU mouse: an abandon from a frame's stamp keeps the motion banked while stopped\n");
}

inline void runAll()
{
    goBackWithoutTouchingTheNetwork(false);
    goBackWithoutTouchingTheNetwork(true);
    goBackWithoutDroppingARawFrame();
    abandonedReplayWritesNoBlock();
    abandonKeepsIicMotionBankedWhileStopped();
    for (const VideoStandard standard : {VideoStandard::NTSC, VideoStandard::PAL}) {
        for (const TimerCard c : {TimerCard::Mockingboard, TimerCard::Phasor, TimerCard::EchoTms})
            goBackWithTimerInterrupts(c, standard);
        for (const MouseKind m : {MouseKind::Mame, MouseKind::AppleWin, MouseKind::IIcIou})
            goBackWithTheMouse(m, standard);
    }
    goBackOverSsiRateAnchors();
}

} // namespace replaycases
