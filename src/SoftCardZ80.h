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

// SoftCardZ80 — Microsoft SoftCard (Z-80) slot card. Phase 2 of the
// CP/M plan; the CPU core itself is the standalone pom2::Z80 (see Z80.h).
//
// Ported from [D] MAME src/devices/bus/a2bus/a2softcard.cpp @ mame0289
// (f34f0250) (R. Belmont, BSD-3-Clause) — line references in the .cpp —
// and checked against [B] Microsoft's "SoftCard: Software and Hardware
// Details" manual, pp. 2-30 to 2-34 (mirrors.apple2.org.za, Apple II
// Documentation Project, Interface Cards/Z80 Cards/Microsoft SoftCard; a
// scan without a text layer, page images read) and the SoftCard rev E
// schematic (same place, a 1443 x 922 PNG: CPU U10 "Z80-A", toggle flip-flop
// U5 clocked by /IOSEL OR R/W through U3). Hardware model:
//
//  - The card is a **DMA bus master**: only one CPU owns the bus at a
//    time. Any WRITE to the card's $CnXX slot-ROM window toggles
//    ownership (MAME `write_cnxx`, a2softcard.cpp:86-107 @ mame0289; [B] manual
//    p. 2-31: "controlled by write commands to the area of memory that
//    normally contains peripheral read-only-memory", the slot's $Cn00-$CnFF,
//    and "another write to the same area … from the SoftCard itself will
//    de-activate" it; the Apple reset forces it off). There is no slot ROM
//    and no DEVSEL behaviour — reads of $CnXX float (the floating bus,
//    SlotPeripheral::openBus; $FF only on a standalone SlotBus).
//  - While the Z80 owns the bus the 6502 is halted (MAME
//    `raise_slot_dma`); toggling back asserts the Z80's WAIT line, so
//    the Z80 *freezes in place* and resumes exactly there next time —
//    the first grant after a reset finds it at PC=$0000, where the bus RESET
//    left it ([B] rev E schematic, page image: only /RES reaches the Z80's
//    /RESET). POM2 resets it again there, as MAME's `m_FirstZ80Boot`: same result.
//  - Z80 memory map = the 6502 space re-arranged so CP/M gets RAM at
//    $0000 and its BIOS windows on the Language Card (MAME dma_r/dma_w,
//    a2softcard.cpp:109-176 @ mame0289; [B] the translator table of manual
//    pp. 2-31/2-32, with switch S1-1 off):
//        Z80 $0000-$AFFF → 6502 $1000-$BFFF   (+$1000)
//        Z80 $B000-$BFFF → 6502 $D000-$DFFF   (LC bank)
//        Z80 $C000-$CFFF → 6502 $E000-$EFFF   (LC)
//        Z80 $D000-$DFFF → 6502 $F000-$FFFF   (LC / ROM)
//        Z80 $E000-$EFFF → 6502 $C000-$CFFF   (I/O + slot ROM space)
//        Z80 $F000-$FFFF → 6502 $0000-$0FFF   (zero page / stack / text)
//    Every access goes through Memory::memRead/memWrite — the real bus —
//    so soft-switch side effects, LC paging and IIe aux paging behave
//    identically for both CPUs. (The Z80 reaches the toggle itself via
//    the $E000 window: 6502 $Cn00 = Z80 $En00.)
//  - **IN and OUT are bus cycles like any other**, at the translated 16-bit
//    port address (B or A in the high byte). [B] Rev E schematic, manual
//    p. 2-36 (page image): the Z80's /IORQ, /MREQ and /M1 are not connected;
//    /RD and /WR alone run the bus, so the card cannot tell a port from
//    memory.
//  - **One Z80 data cycle can be two Apple cycles.** [B] Manual p. 2-30: both
//    rising edges of the Z80's clock fall in phase 1, so every second T-state
//    holds a phase 2 ("each kind of machine cycle always contains one"); the
//    schematic drives the address bus whenever the card is on, outside the
//    refresh, with no /MREQ term. So a 3-T cycle that starts on an odd
//    T-state covers two phase 2s, and a 4-T one (IN, OUT, the read of INC
//    (HL)) always does: a soft switch there is reached twice. R/W is flip-flop
//    U6, cleared by /WR and set again by the next rising clock edge: a store
//    is `write` or `read, write`, an OUT `write, write` or `read, write`.
//    [F] The double access is DERIVED from the drawing and Zilog's figures 5-7
//    (UM008011-0816 pp. 9-11, page images); neither states it. Settled by: a
//    logic analyser on a card.
//    Only $C000-$CFFF is replayed; elsewhere the second access has no effect.
//  - The grant ends in phase 2 of the cycle after the store (U5's second half,
//    clocked by /phase 1), so the Z80 always restarts on an odd T-state.
//  - Z80 clock = 2× the Apple BUS clock, not the 6502's under an
//    accelerator. [B] Manual p. 2-30: the Z80 is "synchronized and phase
//    locked to the Apple clocks … The effective Z-80 clock rate is 2.041
//    MHz" (MAME a2softcard.cpp:42 @ mame0289, `Z80(config, m_z80, 1021800*2)`). So 2
//    Z80 T-states are one bus cycle, which costs cpuHz / stockHz cycles of
//    the CPU budget, above or below 1; `dmaRun` feeds the converted count to
//    Memory::advanceCycles so emuCycles stays in the 6502 domain (video
//    beam / Disk II LSS / audio pacing unchanged).
//
// Not modelled — the four DIP switches: POM2 behaves as with all four OFF,
// which is all MAME models. [B] Rev E schematic and manual pp. 2-31..2-34:
// S1-1 off = the address translation (on, the Z80's addresses reach the bus
// unchanged); S1-2 on = a higher-priority DMA device may take the bus; S1-3
// on wires the Apple's /NMI and S1-4 on its /IRQ to the Z80, which then
// reads $FF in the acknowledge cycle in every interrupt mode (pp. 2-33 and
// 2-34; "The interrupt handler program should not attempt to service the
// interrupt. Instead, control should be passed back to the 6502", p. 2-34).
// Also not modelled: the 6502 "refresh" — the 6502 is let do one memory
// fetch after every Z80 opcode fetch (p. 2-33), discarded, with no wait
// state for the Z80. Switch positions: [B] Microsoft SoftCard manual
// vol. 1, "Installation of the SoftCard", step 1 (printed pp. 1-5/1-6, PDF
// pp. 33-34; asimov `hardware/processors/microsoft_softcard_vol_1_full_
// version.pdf`, page images read) — "Make sure that all of these switches
// are OFF ... This is the standard operating position for Apple CP/M." All
// four off is what POM2 models.

#ifndef POM2_SOFTCARD_Z80_H
#define POM2_SOFTCARD_Z80_H

#include "SlotPeripheral.h"
#include "Z80.h"

#include <cstdint>

class Memory;
class M6502;

class SoftCardZ80 : public SlotPeripheral, private pom2::Z80Bus
{
public:
    SoftCardZ80();

    /// The bus the Z80 drives. Required before the first bus-master
    /// grant; MainWindow wires it at plug time.
    void setMemory(Memory* mem) { mem_ = mem; }
    /// The 6502 to halt when the Z80 takes the bus. Optional but
    /// strongly recommended: without it the 6502 finishes its current
    /// run() chunk (up to 4096 cycles) before the controller notices
    /// the hand-over.
    void setCpu(M6502* cpu) { cpu_ = cpu; }

    std::string_view name() const override { return "SoftCard Z80"; }
    pom2::Z80* z80Core() override { return &z80_; }

    /// $CnXX write = bus-ownership toggle (MAME write_cnxx). Data and
    /// offset are ignored by the hardware.
    void slotRomWrite(uint8_t low8, uint8_t v) override;

    /// Apple II RESET: Z80 reset + card disarmed + first-boot latch
    /// re-set. [B] Rev E schematic: /RES through U6 to the Z80's pin 26 and U5's
    /// clear; the latch is [D] MAME reset_from_bus, a2softcard.cpp:80-84 @ mame0289.
    void onReset() override;
    void onPowerCycle() override { z80_.powerOn(); onReset(); }

    // ── DMA bus mastery (consumed by EmulationController) ────────────
    bool dmaActive() const override { return enabled_; }
    int  dmaRun(int cycles6502) override;
    int  dmaStepOne() override;
    double dmaPhase() const override;
    /// The Z80 is clocked from the Apple bus (MAME a2softcard.cpp:42 @ mame0289,
    /// 1021800 x 2; [B] manual p. 2-30), not by the 6502 accelerator: under a
    /// Zip or TransWarp a bus cycle costs cpuHz / stockHz cycles of the
    /// accelerated budget, and under a FASTChip set below 1 MHz less than one
    /// (bug hunt 2026-12-04: the ratio was clamped at 1, so the Z80 slowed
    /// down with the 6502).
    /// Refused outside [1e5, 1e9] Hz, the last clock kept, as on the other
    /// Z80 cards (ApplicardCard::setCpuClock): a bus cycle costs
    /// cpuHz / stockHz cycles, and a clock of 10 GHz made every one of the
    /// Z80's bus cycles cost ten thousand of the 6502's.
    void setCpuClock(double hz) override { if (hz >= 1e5 && hz <= 1e9) { cpuHz_ = hz; } }
    // Menu pacing advances the whole machine; only hardware clocks divide Z80 work.
    void setMachineCpuClock(double hz) override { setCpuClock(hz); }
    void setStandardClock(double hz) override { if (hz > 0.0) { stockHz_ = hz; } }

    // ── snapshot / rewind ────────────────────────────────────────────
    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The accelerated-cycle carry, beside the blob in a rewind frame.
    void appendReplayPacing(std::vector<uint8_t>& out) const override;
    void loadReplayPacing(const uint8_t* data, std::size_t len) override;

    /// Test/debug hooks.
    const pom2::Z80& z80() const { return z80_; }
    pom2::Z80&       z80()       { return z80_; }
    bool firstBootPending() const { return firstZ80Boot_; }

    /// Session (SessionCardsCpu.cpp): the fraction of an accelerated CPU
    /// cycle owed between two Z80 instructions, which the rewind blob leaves
    /// out (it is non-zero only under an accelerator; a rewind frame
    /// carries it beside the blob: appendReplayPacing). Set it AFTER
    /// loadSnapshotState, which clears it.
    double sessionBusCarry() const { return busCarry_; }
    void   setSessionBusCarry(double v) { busCarry_ = v; }

    /// MAME dma_r/dma_w window arithmetic — exposed for the smoke test.
    static uint16_t xlate(uint16_t z80Addr);

private:
    // pom2::Z80Bus — the Z80's view of the Apple II bus.
    uint8_t z80MemRead(uint16_t addr) override;
    uint8_t z80Peek(uint16_t addr) override;
    void    z80MemWrite(uint16_t addr, uint8_t v) override;
    uint8_t z80IoRead(uint16_t port) override;
    void    z80IoWrite(uint16_t port, uint8_t v) override;

    Memory* mem_ = nullptr;
    M6502*  cpu_ = nullptr;
    pom2::Z80 z80_;

    bool enabled_      = false;   // MAME m_bEnabled — Z80 owns the bus
    bool firstZ80Boot_ = true;    // MAME m_FirstZ80Boot
    int  tCarry_       = 0;       // odd Z80 T-state carried from one instruction to the next
    double cpuHz_      = 0.0;     // 0 = never given: 1 bus cycle = 1 CPU cycle
    double stockHz_    = 0.0;
    double busCarry_   = 0.0;     // fractional accelerated cycles owed
    double busRatio_   = 1.0;     // dmaRun's CPU cycles per bus cycle, for stampAt
    void   stampAt(int t);        // put T-state t of the slice in the 6502's in-flight count
    int    busT() const { return z80_.busT() + tCarry_; }   // the access's first T; odd = holds a phase 2
    /// The Z80 keeps the address up until its next bus access: from T-state
    /// heldNext_ on, each phase 2 reads heldAddr_ again. $Cxxx only.
    void     endHold(int untilT);
    uint8_t  busRead(uint16_t a, int t);
    void     hold(uint16_t a, int t) { heldAddr_ = a; heldNext_ = t; heldM1_ = z80_.opcodeFetches(); }
    static bool isIo(uint16_t a) { return (a & 0xF000) == 0xC000; }
    uint16_t heldAddr_ = 0;
    int      heldNext_ = -1;      // -1 = nothing held
    int      heldM1_   = 0;
    void   beginSlice();          // the 6502's in-flight count cleared, busRatio_ from the clocks
    int    runInstruction();      // one whole instruction; the CPU cycles it advanced
};

#endif // POM2_SOFTCARD_Z80_H
