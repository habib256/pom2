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

// MouseCard — Apple II Mouse Interface card. Port of MAME
// `src/devices/bus/a2bus/mouse.cpp` @ mame0289. The card is a small PCB with:
//
//   * MC68705P3 microcontroller — the on-card CPU running the mouse
//     firmware (Apple part 341-0269), responsible for sampling host
//     mouse motion + buttons and serving the Apple II side.
//   * MC6821 PIA — the bus-side interface. The Apple II 6502 talks to
//     four registers at $C0nX; the PIA bridges them to the MCU.
//   * 8516 EPROM — 2 KB, the Apple II-side firmware (Apple part
//     341-0270-c) bank-switched into the slot ROM window via PIA Port B.
// [B] Apple II Misc. Tech Note #8 (Nov. 1988), Apple II Mouse Card row.
// [C] 341-0270-C bank 0 matches its Pascal ID at $Cn05/07/0B/0C: 38 18 01 20.
//
// [B] Apple schematic 050-0101-A (page image); [D] MAME mouse.cpp:42-59 @ mame0289 — wiring:
//
//   PIA Port A      ↔ MCU Port A      (bidirectional, internal pull-ups)
//   PIA PB4..PB7    ↔ MCU PC0..PC3    (bidirectional)
//   PIA PB1..PB3    →  EPROM A8..A10  (8 banks of 256-byte slot ROM)
//   PIA PB0         ←  sync latch     (an output of the PAL16R4 U2A, pin 17:
//                                      [B] Apple schematic 050-0101-A, page
//                                      image; see beamOnSyncLine)
//   PIA CB1         tied high (10 kΩ pull-up)
//
//   MCU PB0/PB1     ←  mouse X direction / X gate   (POM2 labels X0/X1 ;
//                                                    MAME labels these X1/X0)
//   MCU PB2/PB3     ←  mouse Y direction / Y gate   (Y0/Y1, matches MAME)
//   MCU PB4/PB5     ←  N/C
//   MCU PB6         →  slot IRQ       (active low — firmware writes
//                                      0 to PB6 to assert)
//   MCU PB7         ←  mouse button   (active low: 0 = pressed)
//
//   MCU clock input ≈ 2 MHz (MAME's `M68705P3(config, m_mcu, 2043600)`;
//   the card has no crystal, see setStandardClock below), divided by 4 inside the 68705: 510 900 machine cycles a
//   second, half the Apple II clock. POM2 paces the MCU from the Apple II's
//   `advanceCycles()` budget at that 1:2 ratio.
//
// Slot ROM bank-select. The 2 KB EPROM holds 8 banks of 256 bytes.
// The active bank is `(PIA Port B & 0x0E) << 7` — i.e. PB1, PB2, PB3
// drive A8, A9, A10 of the EPROM. The Apple II reads the slot ROM via
// the standard $C100-$C7FF window (16 reads return the same byte; the
// firmware writes PIA Port B, then the next slot-ROM read reflects the
// new bank). [B] Schematic 050-0101-A: 2716 pins 23, 22, 19; [D] MAME mouse.cpp:277, 293 @ mame0289: `m_rom[offset | m_rom_bank]`.
//
// IRQ generation. The MCU drives PB6 low to assert the slot IRQ. POM2
// forwards this to the slot IRQ with SlotPeripheral::assertIrq — from
// onMcuPortWrite when the MCU writes port B, and again after a restore. The PIA's IRQ-A and IRQ-B outputs
// (pins 38, 37) are not connected: [B] the same schematic; [D] MAME
// mouse.cpp:296-302 @ mame0289 wires them to empty stubs.
//
// What's NOT modelled (deliberate, scope-bounded omissions):
//
//   * The PAL16R4 sequencer at U2A. It glues E-clock and read/write
//     strobes into the PIA's chip-select path. We dispatch directly via
//     the SlotBus → PIA bridge, which is functionally equivalent for
//     all firmware-visible behaviour but the sync latch, which
//     beamOnSyncLine answers by the ROM's contract, not the PAL's known logic.
//   * Mouse motion clamping ranges from `ClampMouse`. The MCU firmware
//     handles all clamping; POM2 just feeds raw host pixel deltas.

#ifndef POM2_MOUSE_CARD_H
#define POM2_MOUSE_CARD_H

#include "M68705P3.h"
#include "MC6821.h"
#include "SlotBusClock.h"
#include "SlotPeripheral.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>

class MouseCard : public SlotPeripheral
{
public:
    double busClockFraction() const override { return busClock_.fraction(); }
    void setBusClockFraction(double f) override { busClock_.setFraction(f); }
    static constexpr int kDefaultSlot = 4;

    /// Construct in `slot` (default 4). Call `loadRoms()` before plugging
    /// the card into the slot bus. IRQ routing is auto-wired by SlotBus
    /// via `SlotPeripheral::assertIrq()` — no manual CPU wiring required.
    explicit MouseCard(int slot = kDefaultSlot);

    int getSlot() const { return slot_; }

    /// Load both Apple-copyright ROMs. `slotRomPath` must be exactly
    /// 2048 bytes (the EPROM dump, Apple 341-0270-c.4b); `mcuRomPath`
    /// must also be 2048 bytes (the MCU program ROM, Apple 341-0269.2b).
    /// Returns false on size mismatch or open failure. Without both
    /// ROMs the card refuses to plug — MainWindow's
    /// `plugSlotsFromSettings()` checks the result.
    bool loadRoms(const std::string& slotRomPath, const std::string& mcuRomPath);
    /// The same two dumps from memory (a session carries them): 2048 bytes
    /// each, the MCU image as its file is (chip $0000 first).
    bool installRoms(const uint8_t* slotBytes, std::size_t slotLen,
                     const uint8_t* mcuBytes, std::size_t mcuLen);
    const std::array<uint8_t, 0x800>& slotRomImage() const { return slotRom; }
    const std::array<uint8_t, 0x800>& mcuRomImage() const { return mcuRomImage_; }

    bool isReady() const { return slotRomLoaded && mcu.isRomLoaded(); }

    /// The 'MSE1' blob's exact size — a session record (kind 23) is that
    /// blob, which carries no cycle stamp: the MCU is paced by the cycles it
    /// is handed, and its whole state (registers, RAM, ports, timer,
    /// interrupt latches) is inside.
    static constexpr std::size_t kSnapshotBytes =
        21 + M68705P3::kSnapshotBytes + MC6821::kSnapshotBytes;
    void seedHostMouse(uint8_t x, uint8_t y, bool button) override;

    /// Host-mouse position update. `rawX` and `rawY` are running
    /// counters in Apple II screen-coordinate units (0..0xFF wrap is
    /// fine; the MCU firmware computes deltas via 8-bit subtraction
    /// with wrap). `button` is true while the mouse button is held.
    /// Called from the UI thread once per frame.
    void setHostMouse(uint8_t rawX, uint8_t rawY, bool button);
    bool takesHostMouse() const override { return true; }
    void routeHostMouse(uint8_t x, uint8_t y, bool button) override { setHostMouse(x, y, button); }
    /// The running counters the last setHostMouse set (any feeder's): a
    /// second feeder adds its delta to these, or it jumps the cursor.
    uint8_t hostCounterX() const { return hostSetX_; }
    uint8_t hostCounterY() const { return hostSetY_; }
    /// Motion the host has pushed that the MCU has not yet turned into
    /// quadrature edges — the "previous push not consumed" test of a
    /// closed-loop absolute drive (MouseSync.h's rule; pom2::Core::setMouse).
    bool hostMotionPending() const
    {
        return hostAcc_[0].load(std::memory_order_relaxed) != 0 ||
               hostAcc_[1].load(std::memory_order_relaxed) != 0 ||
               countAxis[0] != 0 || countAxis[1] != 0;
    }

    /// Telemetry: total MCU machine cycles actually retired since the last
    /// `onReset()`. Divided by the CPU cycles handed to `advanceCycles()`
    /// this must converge on MCU_CLOCK_NUMERATOR / MCU_CLOCK_DENOMINATOR
    /// (0.5), i.e. [D] MAME mouse.cpp:188 @ mame0289 `M68705P3(…, 2043600)` divided by 4
    /// against the 1.02 MHz bus. Pinned by tests/mouse_card_smoke_test.cpp — dropping
    /// the run overshoot instead of billing it used to clock the MCU
    /// 26-50 % fast. Never affects emulation.
    uint64_t mcuCyclesRun() const { return mcuCyclesRun_; }

    // ─── SlotPeripheral overrides ──────────────────────────────────────
    std::string_view name() const override { return "Mouse"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    uint8_t slotRomRead(uint8_t low8) override;
    // Side-effect-free view for the debugger (bug hunt 2026-11-18: without
    // it the stepper read $00 here and F8 over a call into this ROM ran away).
    bool peekSlotRom(uint8_t low8, uint8_t& out) const override
    {
        out = slotRom[static_cast<size_t>(low8) | romBank];
        return true;
    }

    void    advanceCycles(int cycles) override;
    void    onReset() override;

    /// Snapshot/rewind: 'MSE1'-tagged blob wrapping the embedded
    /// M68705P3 MCU (registers + 112 B RAM + ports + timer + interrupt
    /// latches) and the MC6821 PIA, plus the card's own bridge state
    /// (ROM bank, PIA→MCU port shadows, quadrature counters, pacing).
    /// The MCU is the reason this card was the last one without
    /// serialization: a rewind mid-mouse-interrupt used to drop the
    /// restored firmware into the LIVE MCU's handshake.
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    void appendSdkInput(std::vector<uint8_t>& out) const;
    bool loadSdkInput(const uint8_t* data, std::size_t size, bool apply);
    /// A replay's check (SlotPeripheral.h): the whole blob — the 68705's
    /// registers, its 112 bytes of RAM (where the firmware keeps the
    /// position, the clamps, the mode), its ports and timer, the PIA, the
    /// ROM bank and the quadrature state. The host feeds the MCU through
    /// hostX/hostY/hostButton and the banked motion; those are put back with
    /// each frame (appendReplayInput), so a replay polls what the original
    /// run polled and arrives on the same MCU.
    void appendReplayWitness(std::vector<uint8_t>& out) const override
    {
        appendSnapshotState(out);
    }
    void appendReplayInput(std::vector<uint8_t>& out) const override { appendSdkInput(out); }
    void loadReplayInput(const uint8_t* data, std::size_t len) override
    {
        (void)loadSdkInput(data, len, /*apply=*/true);
    }
    bool hostMouseStandsAt(uint8_t x, uint8_t y, bool button) const override
    {
        return hostSetX_ == x && hostSetY_ == y &&
               hostButton.load(std::memory_order_relaxed) == button &&
               hostAcc_[0].load(std::memory_order_relaxed) == 0 &&
               hostAcc_[1].load(std::memory_order_relaxed) == 0;
    }
    void    onUnplug() override;
    /// [B] Apple schematic 050-0101-A (A// Mouse Board): there is NO crystal
    ///     — X1/X2 are jumper pads; the 6805's EXT input (pin 4) takes the
    ///     "2 MHZ CLOCK" from the PAL16R4 U2A (pin 18), which is fed Q3
    ///     (P1-37). So the MCU follows the BUS clock (PAL included), never
    ///     an accelerator: under a TransWarp or a Zip it ran 3.6-4x fast and
    ///     its 60 Hz VBL interrupt with it. Same split as MockingboardCard
    ///     (SlotBusClock.h).
    /// [D] MAME mouse.cpp:188 @ mame0289 — M68705P3(config, m_mcu, 2043600).
    void    setCpuClock(double hz) override { busClock_.setCpuClock(hz); }
    // Menu pacing fast-forwards this device along with the machine.
    void    setMachineCpuClock(double hz) override { busClock_.setCpuClock(hz); }
    void    setStandardClock(double hz) override { busClock_.setBusClock(hz); }

private:
    int slot_;
    M68705P3 mcu;
    MC6821   pia;
    std::array<uint8_t, 0x800> slotRom{};
    std::array<uint8_t, 0x800> mcuRomImage_{};   // the 341-0269 file, verbatim
    bool     slotRomLoaded = false;

    // EPROM bank-select: 0..0x700 in steps of 0x100 (8 banks of 256 B).
    uint16_t romBank = 0;

    // PIA → MCU bridge state. The PIA's writepa / writepb callbacks
    // marshal here, then push to the MCU via setPortInput.
    uint8_t portAtoMcu = 0xFF;     // Port A: pulled up
    uint8_t portCtoMcu = 0x00;     // PB4-7 / PC0-3: NOT pulled up (MAME tspb=0)

    // Slot IRQ contribution is tracked by SlotPeripheral (edge-only
    // delivery via assertIrq); MAME-faithful set/clear semantics emerge
    // automatically from the base class's irqAsserted_ cache.

    // Host mouse state. Updated from setHostMouse (UI thread); read
    // from mcuPortBRead (CPU thread). std::atomic keeps the writes
    // visible across threads without a mutex — the values are scalar.
    std::atomic<uint8_t> hostX { 0 };
    std::atomic<uint8_t> hostY { 0 };
    std::atomic<bool>    hostButton { false };
    // Motion banked by setHostMouse since the MCU last read it, per axis.
    std::atomic<int>     hostAcc_[2] = { 0, 0 };
    // The counter the previous update set; starts where hostX/hostY start.
    uint8_t              hostSetX_ = 0, hostSetY_ = 0;

    // Per-axis running quadrature state, lifted from MAME's m_last /
    // m_count arrays. Each call to mcuPortBRead emits at most one
    // quadrature edge per axis (CLK toggle + DIR set/clear).
    int16_t lastAxis[2] = { 0, 0 };
    int16_t countAxis[2] = { 0, 0 };
    uint8_t portBState = 0xFF;     // running snapshot of MCU PB pins

    // MCU pacing — the 68705 retires half a machine cycle per bus cycle. Holds the
    // signed cycle budget owed to the MCU: advanceCycles credits it and
    // debits what `mcu.run()` actually retired, so the instruction the
    // MCU was mid-way through when the budget expired is paid for out of
    // the next tick instead of being run for free. Goes negative while a
    // long instruction is being amortised.
    int mcuCycleAccum = 0;
    pom2::SlotBusClock busClock_;   // CPU cycles -> unaccelerated bus ticks

    // Telemetry only (see mcuCyclesRun()); not part of the snapshot blob.
    uint64_t mcuCyclesRun_ = 0;

    // ── Internal hooks ────────────────────────────────────────────────
    /// PB0, the sync latch: true (the pin low) while the beam is on line
    /// 191, the last visible one, and always on a bus with no beam.
    /// [C] 341-0270-C $21F-$2D5: on a machine whose $FBB3 is not $06,
    ///     INITMOUSE clears HGR page 1, stores $01 at $3FD0 and $3FE0 (line
    ///     191, columns 0 and 16), shows it, and polls PB0 until two reads
    ///     16 cycles apart are both 0: the 6805's 60 Hz timer starts there,
    ///     next to VBL. A //e polls $C019 instead.
    /// [B] The PAL itself does something else (U2A fuse map, "Mouse - PAL16R4",
    ///     JEDEC, ReactiveMicro; pins on Apple 050-0101-A, page image): PB0 =
    ///     NOT D0 of the bus at the last $C800-$CFFF access, sampled as Q3
    ///     falls. The ROM's `LDA $CFFF` samples the scanner's byte, a $01.
    /// NOT followed, on purpose: a model of the 44-cycle loop locks from every
    ///     start in 262 lines (line 191, column 0, 0.6 s at worst) but from 6 %
    ///     of the starts in 312, the rest waiting 2.8 s for the ROM's give-up
    ///     and leaving the timer at a chance phase. This rule gives the ROM its
    ///     intent on both. [F] What a real PAL ][+ does: the phase of the VBL
    ///     interrupt after INITMOUSE on one.
    bool beamOnSyncLine() const;
    void onPiaPortAOut(uint8_t v);
    void onPiaPortBOut(uint8_t v);
    void onMcuPortWrite(int port);
    uint8_t onMcuPortRead(int port);
    uint8_t mcuPortBRead();
    void    updateAxis(int axis, uint8_t dirBit, uint8_t clkBit);
};

#endif // POM2_MOUSE_CARD_H
