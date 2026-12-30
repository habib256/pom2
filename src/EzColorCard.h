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

// EzColorCard — "E-Z Color Graphics Interface", Steve Ciarcia, BYTE, August
// 1982: a TI TMS9918A video display processor with 16 KB of VRAM on a slot
// card, 10.738635 MHz crystal, its own video output. Catalog key `ezcolor`.
// [B] BYTE Aug. 1982 Fig. 4 (p. 65): the card decodes /DS + R/W + A0 only,
// so every even $C0nX is the VDP's data port (VRAM read / write) and every
// odd one its register port (status read / address and register writes) —
// MAME's ezcgi reads $FF above $C0n1, which the schematic contradicts
// (EzColorCard.cpp). The bus /RESET reaches the VDP through jumper JP1.
// No ROM.
//
// /INT and jumper JP2. [B] Fig. 4 runs the VDP's /INT through JP2 to bus
// pin 29, /NMI; the text calls INT and Reset/Sync "jumper connections ...
// available for various optional enhancements", so a card without JP2 has
// no interrupt at all. POM2 models the jumper (`setInterruptWiring`,
// setting `ezcolor_interrupt`): `Nmi` — the DEFAULT — is the published
// wiring, `Open` the card with JP2 left off, and `Irq` a card rewired to pin
// 30, which is how [D] MAME ezcgi.cpp:123 @ mame0289 wires it. The default
// was IRQ until 2026-11-16, when pom2games, the software written for POM2's
// card, asked for the schematic's (CARDS-016). The NMI is the bus's /NMI
// line (SlotPeripheral::assertNmi): edge-triggered, wire-OR'd.
//
// A guest handler on NMI gets nothing saved: [C] every slotted machine's ROM vectors $FFFA straight
// to $03FB. The IRQ path differs by machine — the ][ / ][+
// Monitor stores A at $45 first ($FA40, $FA86 in the 1977 ROM: STA $45 … JMP ($03FE)); the
// enhanced //e pushes A, X, Y and the memory state and takes the handler's
// RTI back into the ROM ($C3FA → $C400 … $FC74: JMP ($03FE)). So a handler
// shared by both vectors starts at $03FB with STA $45 (pom2games' note).
//
// The VDP is POM1's TMS9918 (TMS9918.h, imported as-is): sprites with the
// 4/5th-sprite and collision flags, the four modes, the access window, the
// progressive raster. The access window is ENFORCED — silicon-strict mode,
// on from construction: a data access that comes before the chip has served the
// last one takes its place, so a byte or two are lost and the rest stay in step,
// as measured on a TMS9928A ([F] writes on a 9918A; TMS9918.h, owedIncrements), and it is counted
// (`vdp().droppedWriteCount()`).
// The slots come from openMSX's TMS9918 tables, so the gap needed depends on
// the mode and the beam (~2 cycles in VBlank but its last line, or with the
// display off; more during the active lines) rather than a fixed figure. Strict mode also
// makes R1 bit 7 select the 4K / 16K DRAM mapping: all 16 KB stay reachable in
// both, only rearranged ([B] TMS9918A Data Manual, R1; [D] openMSX
// VDPVRAM.cc:290-355 @ a0a4f24199 — its two branch comments are swapped,
// VDP.cc:1507 — and meisei vdp.c:365-372 @ pipagerardo 1f0c777a46be agree;
// TMS9918::remapVramForR1Bit7. [A] second-hand: C. MacDonald on a TMS9929A
// with the same eight 16Kx1 DRAMs as Fig. 4). Writes catch the raster up to the beam first and a
// status read syncs the sprite scan and the frame flag to it (POM1's Étapes 0/1), with the
// in-flight cycles of the CPU's current instruction — and the access window
// is judged at that same cycle (TMS9918::fireDueAccess, bug hunt 2026-12-17).
//
// The VDP keeps its own crystal's time. Its tables (the frame, the access
// slots, the beam) are in nominal NTSC CPU cycles — 1.022727 MHz, POM1's
// host — so the card converts what the Apple's CPU runs through a
// SlotBusClock: an accelerator (TransWarp, Zip, FASTChip) does not make the
// VDP's frames come 3.5-4x as often, a PAL machine does not slow them to
// 59.51 Hz (59.53 with the 17062-cycle frame of the time; bug hunt 2026-10-31).
// The SDK's `attachEzColor` hands the card its core's clock (PAL, accelerator)
// at the plug, as the desktop does.
//
// On an NTSC machine a VDP frame is the Apple's own: 262 lines of 65 cycles, 17030.
// [B] The VDP's line is 342 clocks of 10.738635 MHz / 2 (TI Data Manual) = 912
//     periods of 14.31818 MHz, and so is an Apple line, long cycle included
//     (Sather, Understanding the Apple IIe, Table 3.1 p. 3-5).
// POM2's NTSC clock leaves the long cycle out (CpuClock.h), so the tables' frame
// came to 17067 cycles until 2026-12-25. A PAL machine's clock is an average
// already. [F] Two crystals: the real card drifts by their tolerances, about a cycle a frame.
//
// RESET is the chip's pin, not a power cycle: Ctrl-Reset clears the VDP's
// R0 and R1 only ([B] TI TMS9918A Data Manual § 2.1.7; [D] MAME tms9928a.cpp:
// 766-769 @ mame0289, device_reset, clears all eight) and keeps its 16 KB of DRAM
// (TMS9918::resetPin); a power cycle gives VRAM its power-on contents and
// clears every register.
//
// The card's monitor is not the Apple's: the picture (288 × 216, the 256 ×
// 192 image in its border) is a CardVideoSource that never takes the Apple's
// screen by its own rule. It is shown in Display ▸ Card Monitor — Apple video
// on the main screen plus that panel is the two-monitor set-up the card had —
// or on the main screen with the switch at "Card video".

#ifndef POM2_EZCOLOR_CARD_H
#define POM2_EZCOLOR_CARD_H

#include "CardVideoSource.h"
#include "SlotBusClock.h"
#include "SlotPeripheral.h"
#include "TMS9918.h"

#include <cstdint>
#include <string_view>
#include <vector>

class M6502;

class EzColorCard : public SlotPeripheral, public pom2::CardVideoSource
{
public:
    double busClockFraction() const override { return clk_.fraction(); }
    void setBusClockFraction(double f) override { clk_.setFraction(f); }
    EzColorCard();

    void setCpu(M6502* cpu) { cpu_ = cpu; }

    /// Where jumper JP2 takes the VDP's /INT (header). Changing it moves the
    /// wire with the power on: the old line is released, and the new one is
    /// pulled at once if /INT is low (an NMI then fires on that edge).
    enum class InterruptWiring : uint8_t { Irq, Nmi, Open };
    void setInterruptWiring(InterruptWiring w);
    InterruptWiring interruptWiring() const { return wiring_; }
    /// The settings spelling: "irq" | "nmi" | "open"; anything else is Nmi.
    static InterruptWiring parseInterruptWiring(std::string_view s);
    TMS9918&       vdp()       { return vdp_; }
    const TMS9918& vdp() const { return vdp_; }

    // ─── SlotPeripheral ─────────────────────────────────────────────────
    std::string_view name() const override { return "E-Z Color (TMS9918A)"; }
    uint8_t deviceSelectRead (uint8_t low4) override;
    void    deviceSelectWrite(uint8_t low4, uint8_t v) override;
    void    advanceCycles(int cycles) override;
    void    onReset() override;
    void    onPowerCycle() override;
    /// The emulated CPU clock (accelerated, PAL…), for the conversion to the
    /// VDP's own time (header).
    void    setCpuClock(double hz) override { clk_.setCpuClock(hz); }
    // Menu pacing fast-forwards this device along with the machine.
    void    setMachineCpuClock(double hz) override { clk_.setCpuClock(hz); }
    /// The video standard's clock: tells NTSC from PAL (header).
    void    setStandardClock(double hz) override;
    void    appendSnapshotState(std::vector<uint8_t>& out) const override;
    void    loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The VDP's registers and latches and a digest of its 16 KB: the 6502
    /// stores into that DRAM through the data port and reads it back later,
    /// and a replay must find the same. JP2 is a setting, not in the blob.
    void    appendReplayWitness(std::vector<uint8_t>& out) const override;

    // ─── CardVideoSource ────────────────────────────────────────────────
    bool ownsScreen(bool, bool) const override { return false; }   // its own monitor
    bool takesMonitor() const override { return false; }
    int  pictureWidth()  const override { return TMS9918::kFullWidth; }
    int  pictureHeight() const override { return TMS9918::kFullHeight; }
    void paintPicture(uint32_t* dst, uint32_t lit, uint32_t dark,
                      uint64_t emuCycles, double cpuHz) const override;

private:
    int inFlight() const;
    /// Publish /INT on the line JP2 selects. `restoring` = from a snapshot:
    /// an NMI level is restored with no edge (the saved machine took it).
    void updateIrq(bool restoring = false, int cyclesAgo = 0);   // SlotPeripheral::assertNmi

    TMS9918 vdp_;
    M6502* cpu_ = nullptr;
    pom2::SlotBusClock clk_;   // CPU cycles → the VDP's nominal-NTSC cycles
    InterruptWiring wiring_ = InterruptWiring::Nmi;
};

#endif // POM2_EZCOLOR_CARD_H
