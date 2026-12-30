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

// AlsCpmCard — Advanced Logic Systems "The CP/M Card" (1982): a 6 MHz Z80B
// with 64 KB of its own, running ALS's CP/M Plus. No emulator had it, and
// this model was first read off ALS's own software (CP/M 3.01C,
// CPM3.SYSTEM / ZBOOT / CPM3.SYS — disassembly notes in DEV.md § ALS "The
// CP/M Card", from CARDS-011), grade [C], and its User's Guide § 5, [B].
//
// THE SCHEMATIC. ALS's own, "CP/M CARD" rev A, 05-04-83, two sheets, in
// github.com/mildstorm/TheCPMCard @ aa57c4ef (`CPM/CPM Card Schematic.pdf`;
// the companion of AppleWin's unmerged PR #1542; no licence stated). Read
// 2026-12-04 on the page images themselves — `pdfimages` extracts them at
// 600 dpi, 1 bit (4908 x 6552 and 4854 x 6558 pixels), viewed rotated and
// cropped at native resolution. What it shows, every [B] below:
//   Sheet 2, "INTERRUPT REAL TIME CLOCK": U1, a CD4020 14-stage counter,
//     counts the Apple's phase 1 (edge pin 38, through R8 110 ohm / C7
//     200 pF into its clock, pin 10); its reset (pin 11) is tied to ground
//     with VSS, so it is never reset. Its pin 3 is labelled "62Hz" and its
//     pin 7 "64KHZ". [B] TI CD4020B data sheet SCHS030D (rev. Dec. 2003)
//     p. 1, terminal assignments, read on the page image: pin 3 = Q14, pin
//     7 = Q4, pin 10 = the input (counting on its falling edge), pin 11 =
//     RESET. So the tick is phase 1 / 16384: 62.29 Hz on an NTSC machine (62.42 of POM2's seconds),
//     61.99 Hz on a PAL one. Q14 clocks U27 (74LS74, pins 8-13), D tied to
//     ground, /CLR to VH: a tick sets the request (Q low), and only /INTAK
//     clears it, on /PR — U28 (74LS32) ORs /M1 and /IORQ, the interrupt
//     acknowledge cycle, in every interrupt mode. Neither /RESET nor
//     anything else reaches U1 or that flip-flop.
//   Sheet 2: U29 (74LS08) ANDs U27's Q with /APIRQ (edge pin 30): the Z80's
//     /INT is the tick OR the Apple's /IRQ line.
//   Sheet 2: U13 (74LS125). During /INTAK it drives D3 low (its input
//     grounded); during an I/O read (/RD OR /IORQ, U28) it puts /APIRQ on
//     D0. Sheet 1: RP3, 10 k, pulls D0-D2 and D4-D7 up — not D3. So the
//     acknowledge reads $F7 (RST 30 in IM 0), and an IN from any port reads
//     $FF, or $FE while an Apple card asserts /IRQ. [F] D3 in that IN has no
//     driver and no pull-up: it floats, taken as 1 here.
//   Sheet 2, "BANK SWITCH": the other half of U27 latches D0, clocked by
//     U11 (74LS260) from /IORQ, /WR and clock terms — no address line: the
//     port is not decoded. /RESET clears it to bank 0.
//   Sheet 1: the Z80B's /NMI (pin 17) is tied to +5 V; its /RESET (pin 26)
//     comes from the Apple's (edge pin 31).
// [D] github.com/mildstorm/TheCPMCard @ aa57c4ef, `mame/src/devices/bus/
// a2bus/a2cpmcard.cpp` (an unmerged MAME port written from the same
// schematic) reads the clock box the same way.
//
//  - **Bus mastery** works as on the SoftCard: any write to the card's
//    $Cn00-$CnFF page, by either CPU, toggles the Z80 on or off; while it
//    runs the 6502 is halted (the manual's "DMA device"). The first grant
//    after a reset starts the Z80 at $0000.
//  - **Two banks** chosen by `OUT`, data bit 0. [B] User's Guide § 5.2
//    p. 28 (page image): "write a 0 to select Bank 0, or 1 to select Bank 1
//    in I/O location 0F0H" — port $F0. [C] 3.01C's BIOS SELMEM ($F944)
//    instead writes $F0 (bank 0) or $FF (bank 1) to port $00. [B] The
//    schematic decodes no address line (above), so both readings work.
//  - **Bank 0 is the Apple**, through the SoftCard's map with Z80 A15
//    inverted, below $E000:
//        Z80 $0000-$2FFF → Apple $9000-$BFFF
//        Z80 $3000-$5FFF → Apple $D000-$FFFF   (language card / ROM)
//        Z80 $6000-$6FFF → Apple $C000-$CFFF   (I/O, slot ROMs)
//        Z80 $7000-$7FFF → Apple $0000-$0FFF
//        Z80 $8000-$DFFF → Apple $1000-$6FFF
//    [C] Evidence: CPM3.SYSTEM loads ZBOOT at Apple $9000 and CPMLDR at
//    $9100 and the Z80 runs them at $0000 and $0100; the 6502/Z80 call page
//    lives at Apple $0300 and is entered at Z80 $7300; ZBOOT tells the ALS
//    from a SoftCard by finding no RAM at Z80 $5000 (Apple $F000, ROM);
//    CPM3.SYS's banked BDOS/BIOS sit at $2B00-$5FFF, i.e. Apple $BB00-$BFFF and
//    the language card. The schematic puts the map in U26, a
//    512 x 8 bipolar PROM (Raytheon R29623) indexed by Z80 A15-A8, A15
//    inverted, pin 19 high. Its contents confirm every line above: a dump
//    read from the chip by a third party, not checked against a second card
//    — github.com/mildstorm/TheCPMCard @ 3baedff7 (2026-12-11), `mame/roms/
//    a2cpmcard.zip`, r29623.u26, CRC32 7b010a70 (their README: 15 reads, all
//    identical). The PROM also maps Z80 $E000-$EFFF to Apple $7000-$7FFF.
//    [F] It does not settle where the window ENDS, which is the LOCAL gate's
//    doing. $E000 is used: [B] the Guide's Fig. 5-1 p. 28 (page image), and
//    [C] 3.01C started from ProDOS holds it as its common memory base (System
//    Control Block + 5DH: CP/M Plus Programmer's Guide p. A-6, text layer).
//    [B] Sheet 2 draws LOCAL as NAND(BNK0, /A15) (U21), an end at $7FFF: that
//    start fails with it (it loads bank-0 $A780-$DFFF), the 3.01C and 3.01B2
//    floppies (common base $6000) boot with either. [D] the mildstorm port
//    takes $F000: all three run too. Settled by: a real card.
//  - **Bank 1** is card RAM $0000-$DFFF (56 KB of TPA); **$E000-$FFFF**
//    is card RAM common to both banks ([C] 3.01C's resident BDOS/BIOS at
//    $F200; [B] the 1982 Guide's Fig. 5-1 p. 28 shows BDOS part 1 at F900H
//    and the BIOS at FD00H, an earlier version).
//    56 + 8 = the card's 64 KB. Apple $8000-$8FFF is not reachable from the
//    Z80, nor is $7000-$7FFF with the window ending at $E000 (ALS keeps its 6502 RWTS at $8800).
//  - **Real-time clock**: [B] phase 1 / 16384 (above), RST 30 in IM 0. The
//    BIOS handler at $FB94 counts 60 ticks to the second [C], so CP/M
//    Plus's clock GAINS about 4 % (62.29 / 60) on a real card, and here: the
//    silicon is the reference (until 2026-12-04 this was a 60 Hz tick, the
//    rate the BIOS counts, so the clock kept true time). The request is
//    cleared by the acknowledge cycle (z80IntAck), whatever the interrupt
//    mode — the BIOS puts its vectors at both $0030 and $0038 of bank 1 and
//    reads no port; until 2026-12-04 it was cleared only when the Z80 landed
//    on $0030, so an IM 1 or IM 2 entry left it asserted for good. The
//    Apple's /IRQ joins the tick on /INT, and every IN reads it on D0.
//  - **Speed**: 6 MHz on its own RAM. An access to the Apple is a DMA cycle
//    on the Apple's bus: it waits for the next bus-cycle edge and then takes
//    that whole cycle (~0.98 µs) where its own 3 T-states would take 0.5 —
//    the manual's "2 MHz for the instant it directly controls" the Apple.
//    Timing is kept in Apple bus cycles, with the fraction of the cycle the
//    Z80 has reached carried from one instruction to the next, so the wait
//    depends on where in the bus cycle each access falls.
//    NOT modelled: [B] sheet 2 clocks the Z80 in bank 0 from the Apple's 7M
//    (edge pin 36, U30, U29 pins 4-6), not the 12 MHz crystal, with U22's K
//    = BNK1 OR phase 1 (U14): 2 T-states per bus cycle by our count, ~2 MHz,
//    card RAM included. Here card RAM runs at 6 MHz in both banks. [D] The
//    mildstorm port gates the 12 MHz clock instead (3 MHz on average).
//    [B] Opcode fetches in bank 1, same drawing: /RAS OR /M1 (U14), through
//    U18, clocks U6, which masks a 12 MHz pulse ahead of the divide by two
//    (U22): each lasts AT LEAST 4.5 T, the value used (kM1StretchT). [F] The
//    exact count: U18's /RFSH input may mask a second pulse (5 T). Settled
//    by: a scope on the masked clock, or a timed NOP loop on a card.
//    [B] While the 6502 owns the bus the Z80 stops, card RAM included: U22
//    pin 8, a toggle clocked by a write to $CnXX (U28, U30), is the Z80's
//    /WAIT with no address or bank term. [A by report] After RESET a real card
//    under repair reads about 0.2 V there (mildstorm/TheCPMCard @ fdeb2f36,
//    repair/README.md), a static level only. [D] The mildstorm port lets it run
//    on from its own RAM. LEAD, by reading: the Apple address and write path
//    has no /MREQ term, so an OUT or IN with A15 = 0 in bank 0 may also run a
//    cycle on the Apple's bus. ALS's BIOS never does one.

#ifndef POM2_ALS_CPM_CARD_H
#define POM2_ALS_CPM_CARD_H

#include "SlotPeripheral.h"
#include "Z80.h"

#include <array>
#include <cstdint>

class Memory;
class M6502;

class AlsCpmCard : public SlotPeripheral, private pom2::Z80Bus
{
public:
    static constexpr double kZ80Hz = 6'000'000.0;
    /// [B] at least this much, [F] exactly: T-states U6 adds to each opcode
    /// fetch in bank 1 (header, Speed).
    static constexpr double kM1StretchT = 0.5;
    /// [B] The tick: Q14 of a CD4020 counting phase 1 (header).
    static constexpr uint64_t kTickDivider = 16384;
    /// [B] The byte the card drives in the interrupt acknowledge: D3 low,
    /// the rest pulled up — RST 30 in IM 0 (header).
    static constexpr uint8_t kRst30 = 0xF7;

    AlsCpmCard();

    void setMemory(Memory* mem) { mem_ = mem; }
    void setCpu(M6502* cpu) { cpu_ = cpu; }

    std::string_view name() const override { return "ALS CP/M Card"; }
    pom2::Z80* z80Core() override { return &z80_; }

    /// $CnXX write = bus-ownership toggle.
    void slotRomWrite(uint8_t low8, uint8_t v) override;
    /// The bus RESET: the Z80 (its /RESET is the Apple's) and the bank latch
    /// (/CLR) — [B] sheets 1 and 2. NOT the clock: the CD4020's reset is
    /// grounded and the tick flip-flop's /CLR tied high, so a pending tick and
    /// the tick's phase survive a Ctrl-Reset (until 2026-12-04 both were
    /// cleared here).
    void onReset() override;
    /// Power off and on: the card's DRAM does not keep the last session.
    /// Left to the default (onReset), all of it survived a cold boot, so the
    /// card's own firmware could take it for a warm start (bug hunt
    /// 2026-11-17). [F] Real DRAM powers up in no known pattern; the state
    /// of a freshly plugged card (all zero, the array's initialiser) stands
    /// in for it; POM2 does not model the decay. [F] Nor is the power-up
    /// state of the CD4020 and of the tick flip-flop known: no request, and a
    /// tick one period after the next run, stand in.
    void onPowerCycle() override { ram_.fill(0); tickPending_ = false; nextTick_ = 0; z80_.powerOn(); onReset(); }
    /// The tick deadline is an absolute cycle: after a jump to a LOWER
    /// counter no tick came until it climbed back. clockTicks re-arms from 0
    /// — but only a deadline the counter can no longer be heading for (more
    /// than one period ahead). A restore that brought its own deadline back
    /// with the counter (a session, a rewind frame) keeps it: zeroing it
    /// moved the next tick by up to a period on every session load.
    void onTimeJump() override;

    bool dmaActive() const override { return enabled_; }
    int  dmaRun(int cycles6502) override;
    int  dmaStepOne() override;
    double dmaPhase() const override;
    void setCpuClock(double hz) override;
    // Menu pacing advances the whole machine; only hardware clocks divide Z80 work.
    void setMachineCpuClock(double hz) override;
    void setStandardClock(double hz) override { if (hz > 0.0) { stockHz_ = hz; } }

    void appendSnapshotState(std::vector<uint8_t>& out) const override;
    void loadSnapshotState(const uint8_t* data, std::size_t len) override;
    /// The bus phase and the carry, beside the blob in a rewind frame.
    void appendReplayPacing(std::vector<uint8_t>& out) const override;
    void loadReplayPacing(const uint8_t* data, std::size_t len) override;

    /// Apple address behind a bank-0 Z80 address below $E000.
    static uint16_t xlateBank0(uint16_t z80Addr);

    // Test/debug hooks.
    const pom2::Z80& z80() const { return z80_; }
    pom2::Z80&       z80()       { return z80_; }
    int  bank() const { return bank_; }
    uint8_t cardRam(uint16_t a) const { return ram_[a]; }
    void pokeCardRam(uint16_t a, uint8_t v) { ram_[a] = v; }

    /// Session (SessionCardsCpu.cpp): where in the Apple bus cycle the Z80
    /// stands and the accelerated-cycle carry, both left out of the rewind
    /// blob (its loader zeroes them; a rewind frame carries them beside the
    /// blob: appendReplayPacing). Set them AFTER loadSnapshotState.
    double sessionBusPos() const { return busPos_; }
    double sessionBusCarry() const { return busCarry_; }
    void   setSessionBusPhase(double pos, double carry) { busPos_ = pos; busCarry_ = carry; }

private:
    uint8_t z80MemRead(uint16_t addr) override;
    uint8_t z80Peek(uint16_t addr) override;
    void    z80MemWrite(uint16_t addr, uint8_t v) override;
    void    z80IoWrite(uint16_t port, uint8_t v) override;
    /// [B] Any port: D0 = the Apple's /IRQ, the rest high (header).
    uint8_t z80IoRead(uint16_t port) override;
    /// [B] /INTAK presets the tick flip-flop; the card answers $F7 (header).
    uint8_t z80IntAck(uint8_t latched) override;

    bool appleWindow(uint16_t addr) const { return bank_ == 0 && addr < 0xE000; }
    /// The Apple's /IRQ (edge pin 30): the wire-OR of the slot cards' lines,
    /// as the 6502 sees them (M6502 sources 1-7).
    bool appleIrq() const;
    /// /INT = the tick request OR the Apple's /IRQ (U29).
    void driveInt();
    void clockTicks();
    uint64_t tickPeriod() const;
    void setTickCpuClock(double hz);

    Memory* mem_ = nullptr;
    M6502*  cpu_ = nullptr;
    pom2::Z80 z80_;
    /// $0000-$DFFF bank 1, $E000-$FFFF common.
    std::array<uint8_t, 0x10000> ram_{};

    bool enabled_      = false;
    bool firstZ80Boot_ = true;
    int  bank_         = 0;
    bool tickPending_  = false;
    uint64_t nextTick_ = 0;       // Memory cycle of the next tick (0 = not armed)
    double busPos_     = 0.0;     // where in the current bus cycle the Z80 is (0..1)
    double syncExtra_  = 0.0;     // bus cycles the Apple accesses added, this instruction
    double busCarry_   = 0.0;     // fractional CPU cycles owed (accelerator)
    double cpuHz_      = 0.0;
    bool machineClockSet_ = false; // paced setters stop driving the clock after this hook
    double stockHz_    = 0.0;
    double busPerT_    = 0.0;     // Apple bus cycles per Z80 T-state
    double ratio_      = 1.0;     // CPU cycles per bus cycle (accelerator)
    /// Bus-cycle position of the access in progress, synced to an edge.
    double appleAccess();
    void beginSlice();       // the 6502's in-flight count cleared, ratio_ and busPerT_
    int  runInstruction();   // one whole instruction; the CPU cycles it advanced
};

#endif // POM2_ALS_CPM_CARD_H
