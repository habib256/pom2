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

// Z80 — standalone Zilog Z80 CPU core (Phase 1 of the Microsoft SoftCard /
// CP/M plan). Deliberately independent from the Apple II side: all bus
// traffic goes through the abstract Z80Bus interface, so the core is unit-
// testable on a flat 64 KB RAM (zexdoc/zexall harness) before it ever
// touches Memory. SoftCardZ80 (Phase 2, shipped) implements Z80Bus with
// the SoftCard's six-window address translation ([D] MAME a2softcard.cpp:109-176
// @ mame0289 dma_r/dma_w — NOT a plain +$1000 wrap; see SoftCardZ80.h) and
// routes everything through Memory::memRead/memWrite.
//
// Reference: [D] MAME src/devices/cpu/z80/z80.cpp @ mame0289 (f34f0250)
// (flag semantics, T-states) and [B] Sean Young's "The Undocumented Z80
// Documented" v0.91, 2005 — behaviour measured on Z80s (X/Y flags, MEMPTR,
// IXH/IXL, DD CB result write-back). Validated against Frank Cringle's
// zexdoc + zexall exercisers. zexall checks the undocumented X/Y flags, but
// not MEMPTR itself: its harness runs LD SP,($0111) before every test, so
// WZ = $0112 and BIT n,(HL) must only leave X/Y at 0 (zexall.z80, msbt at
// $0103). WZ is checked by the SingleStepTests z80/v1 sweep (DEV.md § Z80
// core), which compares it directly.
//
// Scope notes:
//  - Documented T-state totals per instruction (returned by step()/run()),
//    and `busT()`: the T-state at which the memory access in progress
//    starts, from the Zilog M-cycle shapes (M1 4 T, read/write 3 T, the 5
//    internal T of (IX+d), the 2 of a DDCB/FDCB op, the 5-T M1 of DJNZ and
//    the block I/O, the acknowledge of an interrupt, the 1 before a stack
//    push). The SoftCard stamps its Apple bus accesses with it. Other
//    internal T-states come after the last access and move no stamp.
//  - IM0 assumes the interrupting device places an RST opcode on the bus.
//    [B] Young § 5.2: any instruction on the bus is executed; [B] Zilog
//    UM008004-1204 pp. 24-25 "Mode 0": "any other instruction such as a
//    3-byte call to any location in memory could be executed". [F] Only RST
//    bytes are modelled: every source POM2 has drives one — the ALS CP/M
//    Card $F7 (RST 30, its schematic: AlsCpmCard.h); the Microsoft SoftCard
//    would read $FF (its manual p. 2-34), but its interrupt switches are not
//    modelled (SoftCardZ80.h).
//  - [B] Zilog UM008004-1204, p. 18, HALT Exit: each halted M1 reads
//    memory and executes an internal NOP. [A by report] T. Brewer, "Z80
//    Special Reset" (redcode/Z80 wiki, 2014, rev. 2025; Zilog, Mostek, SGS
//    NMOS and CMOS parts): PC is already on the byte after HALT and each
//    halted M1 re-reads that byte. Young v0.91 § 5.4 says the HALT byte is
//    re-fetched, which Brewer measured wrong; the pushed PC is the same.
//    Each idle step reads that address on the card's bus and bumps R.
//  - SCF/CCF X/Y = ((Q ^ F) | A) & 0x28, Q = F if the previous instruction
//    wrote F, else 0: the Zilog NMOS rule. [A by report] raxoft/z80test @
//    c490c0ca (P. Rak), CRCs from a real 48K Spectrum with a Zilog Z80; its
//    SCF, CCF and post-CCF vectors run in z80_q_flags, which also pins that
//    POP AF and EX AF,AF' leave Q = 0. [B] Young v0.91, table note 1, copies
//    A alone: the NEC part's behaviour (zexall is blind to it).
//    [D] redcode/Z80 sources/Z80.c @ 0f1244c3: a DD/FD prefix and an interrupt
//    entry leave Q = 0, as here. [A by report] Not every Zilog part follows Q:
//    date code 8039 does, 8811 copies A, 8644 is unstable (hoglet67/Z80Decoder
//    wiki, "Unstable CCF SCF Behaviour"). [A] The SoftCard photographed on
//    mirrors.apple2.org.za (Z80 Cards/Microsoft SoftCard, "v1 - Front")
//    carries a Zilog Z8400A PS of 8304. [F] Which of the three that date
//    does; settled by z80test's "ccf" on a card.
//    [A by report] The SoftCard II and the Applicard are settled: both boards
//    photographed there carry an SGS Z8400BB1 (28341, 88337), the part of the
//    same wiki's "SGS NMOS" (photo: Z8400BB1, 88346), which follows Q, with no
//    random element, at 2.0, 3.5 and 6.0 MHz.
//  - Not modelled, and out of reach of POM2's cards, none of which wires both
//    lines: [D] (Z80 netlist simulation, A. Weissflog, "A new cycle-stepped
//    Z80 emulator", 2021-12-17) a RETN / RETI that changes IFF1 holds INT off
//    for one more instruction; [D] redcode/Z80 wiki, "Interrupts": a second
//    NMI is not taken during the response to the first.

#ifndef POM2_Z80_H
#define POM2_Z80_H

#include "CardTraceSink.h"

#include <cstdint>

namespace pom2 {

/// Abstract bus the Z80 core drives. Implementations: flat 64 KB RAM in
/// the test harnesses; the Z80 cards' own maps (SoftCard, SoftCard II, ALS,
/// Applicard, Premium SoftCard).
class Z80Bus
{
public:
    virtual ~Z80Bus() = default;
    virtual uint8_t z80MemRead (uint16_t addr) = 0;
    virtual void    z80MemWrite(uint16_t addr, uint8_t v) = 0;
    /// 16-bit port address on the bus (B in the high byte for the
    /// register forms). The default is a port nothing answers, $FF; a
    /// card with ports overrides it.
    virtual uint8_t z80IoRead (uint16_t /*port*/) { return 0xFF; }
    virtual void    z80IoWrite(uint16_t /*port*/, uint8_t /*v*/) {}
    /// Side-effect-free read for an observer (the OS-call trace). A bus whose
    /// reads touch a latch or the 6502's I/O must override it.
    virtual uint8_t z80Peek(uint16_t addr) { return z80MemRead(addr); }
    /// The interrupt acknowledge cycle (M1 with IORQ), in every interrupt
    /// mode: returns the byte the interrupting device drives on the data bus
    /// (IM 0 opcode, IM 2 vector low byte; read and ignored in IM 1).
    /// `latched` is the byte setIrqLine() was given. A card whose request is
    /// cleared BY this cycle overrides it — the ALS CP/M Card's tick
    /// flip-flop is preset by INTAK (AlsCpmCard.h). Same shape as MAME's
    /// `irq_acknowledge_callback`.
    virtual uint8_t z80IntAck(uint8_t latched) { return latched; }
};

class Z80;

/// Told of every instruction before it runs — not of an interrupt entry, a
/// HALT idle cycle or the opcode behind a DD/FD prefix. Unset, it costs one
/// pointer test per step(). ONE observer watches every card Z80 (SlotBus::
/// setZ80Observer): it tells them apart by the `Z80&` it is handed — the
/// OS-call trace keeps its BDOS calls in flight per Z80 (OsCallTrace::
/// bdosPending_), so two card Z80s running CP/M at once (a Premium SoftCard
/// //e beside an Applicard) are paired each with its own.
/// Its `onCardLine` (CardTraceSink.h) takes the card's own lines — the
/// SoftCard II's 6502 BIOS calls (SoftCard2Protocol.h) — while it is hung.
class Z80Observer : public CardTraceSink
{
public:
    virtual void onZ80Instruction(const Z80& z80) = 0;
};

class Z80
{
public:
    /// F register bits.
    struct Flag {
        static constexpr uint8_t S  = 0x80;  // sign
        static constexpr uint8_t Z  = 0x40;  // zero
        static constexpr uint8_t Y  = 0x20;  // undocumented (bit 5 copy)
        static constexpr uint8_t H  = 0x10;  // half carry
        static constexpr uint8_t X  = 0x08;  // undocumented (bit 3 copy)
        static constexpr uint8_t PV = 0x04;  // parity / overflow
        static constexpr uint8_t N  = 0x02;  // add/subtract
        static constexpr uint8_t C  = 0x01;  // carry
    };

    /// Full architectural state — snapshot/rewind payload and test hook.
    struct State {
        uint8_t  a = 0xFF, f = 0xFF, b = 0, c = 0, d = 0, e = 0, h = 0, l = 0;
        uint8_t  a2 = 0, f2 = 0, b2 = 0, c2 = 0, d2 = 0, e2 = 0, h2 = 0, l2 = 0;
        uint16_t ix = 0xFFFF, iy = 0xFFFF, sp = 0xFFFF, pc = 0, wz = 0;
        uint8_t  i = 0, r = 0, im = 0;
        bool     iff1 = false, iff2 = false, halted = false;
        bool     irqLine = false, nmiPending = false, afterEi = false;
        uint8_t  irqData = 0xFF;
        /// A DD/FD prefix retired by the previous step() whose opcode
        /// hasn't been fetched yet (0 = none, 1 = IX, 2 = IY). Each
        /// prefix is its own 4-T M1 cycle — but INT/NMI are NOT accepted
        /// between a prefix and its opcode, so step() skips the interrupt
        /// check while this is set. [A by report] Z80 INT Skip v4.1 (P.
        /// Helcmanovsky): 0 interrupts taken in a second of DDs or FDs, 50 of
        /// NOPs, on a Zilog Z8400APS (photo, redcode/Z80 wiki); v5.0 run on
        /// this core agrees. [B] Young § 5.5 (p. 22) found the same ("I imagine
        /// the same holds for NMI"). For NMI: [D] transistor-level
        /// simulation of visual6502's Z80 netlist (A. Weissflog, "Getting
        /// into way too much detail with the Z80 netlist simulation",
        /// 2021-12-06, § Prefix Bytes and Interrupts) — "even non-maskable
        /// interrupts will not trigger during long sequences of DD or FD
        /// prefix bytes", traced on `DD DD` + LD IX,nn with NMI held. A
        /// simulation, not a measurement: the author notes the netlist
        /// (probably a Z8400) differs from original Z80s in some
        /// undocumented behaviour. Folding a whole DD/FD run into one step()
        /// let a prefix sea consume unbounded T-states in one call.
        uint8_t  pendingPrefix = 0;
        /// The last step was LD A,I / LD A,R: an INT accepted on the very
        /// next step clears P/V ([B] Zilog UM008011-0816 pp. 94-95; Z80.cpp
        /// step()). Part of the state since 2026-12-17: a slice, a session
        /// or a rewind frame may end right after that instruction, and
        /// setState() dropping it changed the branch a program takes (bug
        /// hunt 2026-12-17). Misc bit 6 in the blobs (Z80StateBlob.h).
        bool     afterLdAIr = false;
        /// The last step's opcode ($CBxx / $EDxx on those pages, 0 for one
        /// that ran none), stored on every step and decoded only when an SCF /
        /// CCF or a blob asks for Q (deciding it on each step costs several per cent).
        uint16_t lastOp = kWroteF;
        static constexpr uint16_t kWroteF = 0x37, kWroteNoF = 0;
        /// That step wrote no flag, so the Q register is 0 (else Q = F): SCF /
        /// CCF take bits 5 and 3 from ((Q ^ F) | A). See the header.
        bool qClear() const;
        /// What a blob records (misc bit 7): only when an SCF / CCF next
        /// would show it. Clear is what a blob older than 2026-12-24 means.
        bool qClearShows() const { return !pendingPrefix && (f & ~a & 0x28) && qClear(); }
    };

    explicit Z80(Z80Bus& bus);

    /// RESET pin: PC=0, I=R=0, IFF=0, IM0, the other registers
    /// keep their values (grades: reset()).
    void reset();
    /// Power applied: every register at its start value, then as reset().
    void powerOn() { st = State{}; reset(); }

    /// Execute one instruction (or service a pending interrupt, burn a
    /// HALT idle M-cycle, or retire one DD/FD prefix M1 — see
    /// State::pendingPrefix). Returns the T-states consumed. This is the
    /// only execution entry point: budget pacing lives in the caller
    /// (SoftCardZ80::dmaRun, test harnesses) because each has its own
    /// abort condition a generic run() can't know about.
    int step();

    /// Level-triggered maskable INT line. `dataBusValue` is what the
    /// interrupting device drives during the acknowledge cycle (IM2
    /// vector low byte / IM0 opcode).
    void setIrqLine(bool asserted, uint8_t dataBusValue = 0xFF);
    /// Edge-triggered NMI — latched, serviced before the next instruction.
    void triggerNmi();

    bool isHalted() const { return st.halted; }
    /// T-states from the start of the current step() to the access in
    /// progress — valid inside a Z80Bus callback (see the header note).
    int  busT() const { return busT_; }
    /// Opcode fetches (M1 with MREQ, a halted one too) of the last step(): a
    /// card that stretches them reads it. Not the interrupt acknowledge.
    int  opcodeFetches() const { return m1_; }

    void setObserver(Z80Observer* o) { observer_ = o; }
    Z80Observer* observer() const { return observer_; }
    /// Through Z80Bus::z80Peek: no side effect on the card.
    uint8_t peek(uint16_t addr) const { return bus.z80Peek(addr); }

    const State& getState() const { return st; }
    void         setState(const State& s) { st = s; }

    // Register accessors used by tests and (later) debug UI.
    uint16_t getPC() const { return st.pc; }
    void     setPC(uint16_t v) { st.pc = v; }
    uint16_t getSP() const { return st.sp; }
    void     setSP(uint16_t v) { st.sp = v; }
    uint8_t  getA() const { return st.a; }
    uint8_t  getF() const { return st.f; }
    uint16_t getBC() const { return pair(st.b, st.c); }
    uint16_t getDE() const { return pair(st.d, st.e); }
    uint16_t getHL() const { return pair(st.h, st.l); }
    uint16_t getIX() const { return st.ix; }

private:
    // Index-register substitution mode for the current instruction:
    // 0 = HL, 1 = IX, 2 = IY (set by a DD/FD prefix, cleared after).
    enum : int { MODE_HL = 0, MODE_IX = 1, MODE_IY = 2 };

    Z80Bus& bus;
    Z80Observer* observer_ = nullptr;
    State   st;
    int     cyc = 0;   // T-states consumed by the in-flight step()
    int     busT_ = 0; // T-state of the next bus access in this step()
    int     m1_ = 0;   // opcode fetches in this step()

    static uint8_t szpTable[256];   // S,Z,X,Y,parity lookup
    static bool    tablesReady;
    static void    initTables();

    /// Re-derive X/Y/H/PV on the REPEAT branch of INIR/OTIR/INDR/OTDR.
    /// [D] MAME `z80.cpp:580-604` @ mame0289 (f34f0250) block_io_interrupted_flags(); `ioByte` is the
    /// byte just transferred. Must be called AFTER `pc -= 2`. [A] (by
    /// report) the Z80 Block Flags Test v5.0 (P. Helcmanovsky; passes on
    /// Zilog Z8400/Z84C00, Mostek MK3880, NEC D70008, SGS; redcode/Z80 wiki)
    /// — repeating in/ot block ops take X/Y from PC.13/PC.11 and re-derive
    /// H, P/V. The test itself (z80bltst.tap @ 340f6d35) run on this core on
    /// 2026-12-25: its 60 F values and its 390 H-against-B records all match.
    void blockIoInterruptedFlags(uint8_t ioByte);

    // ── bus helpers ──────────────────────────────────────────────────
    uint8_t  rd (uint16_t a) { const uint8_t v = bus.z80MemRead(a); busT_ += 3; return v; }
    void     wr (uint16_t a, uint8_t v) { bus.z80MemWrite(a, v); busT_ += 3; }
    uint8_t  fetchOp() { const uint8_t v = rd(st.pc++); ++busT_; ++m1_; return v; }   // M1: 4 T
    // Low byte first, as the silicon does (M2 then M3): the two reads are
    // sequenced on purpose. Written as `rd(a) | rd(a+1) << 8` their order was
    // unspecified, and GCC at -O2 read the high byte first. Plain RAM cannot
    // tell, but the SoftCard II boot latch serves bytes in call order, so
    // `LD HL,$1234` fed through it came back as $3412 (the 2026-10-31 red
    // nightly, softcard2_card under ASan/RelWithDebInfo).
    uint16_t rd16(uint16_t a) { const uint8_t lo = rd(a); const uint8_t hi = rd(uint16_t(a + 1)); return uint16_t(lo | (hi << 8)); }
    void     wr16(uint16_t a, uint16_t v) { wr(a, uint8_t(v)); wr(uint16_t(a + 1), uint8_t(v >> 8)); }
    uint8_t  fetch8()  { return rd(st.pc++); }
    uint16_t fetch16() { uint16_t v = rd16(st.pc); st.pc += 2; return v; }
    // 5-T M1/internal first, then the HIGH byte: [B] Zilog UM008011-0816 pp. 115, 281.
    void     push16(uint16_t v) { ++busT_; wr(--st.sp, uint8_t(v >> 8)); wr(--st.sp, uint8_t(v)); }
    uint16_t pop16() { uint16_t v = rd16(st.sp); st.sp += 2; return v; }
    void     bumpR() { st.r = uint8_t((st.r & 0x80) | ((st.r + 1) & 0x7F)); }

    static uint16_t pair(uint8_t hi, uint8_t lo) { return uint16_t((hi << 8) | lo); }

    // ── register-pair accessors ──────────────────────────────────────
    uint16_t bc() const { return pair(st.b, st.c); }
    uint16_t de() const { return pair(st.d, st.e); }
    uint16_t hl() const { return pair(st.h, st.l); }
    void setBC(uint16_t v) { st.b = uint8_t(v >> 8); st.c = uint8_t(v); }
    void setDE(uint16_t v) { st.d = uint8_t(v >> 8); st.e = uint8_t(v); }
    void setHL(uint16_t v) { st.h = uint8_t(v >> 8); st.l = uint8_t(v); }

    /// HL / IX / IY depending on the active prefix mode.
    uint16_t idxPair(int mode) const;
    void     setIdxPair(int mode, uint16_t v);

    /// 8-bit register file view, r-field encoding 0..7 = B C D E H L (HL) A.
    /// In IX/IY mode, H/L map to IXH/IXL *unless* the instruction also
    /// touches (IX+d) — callers pass mode=MODE_HL in that case (the real
    /// hardware rule: a memory-form instruction uses the true H/L).
    uint8_t readReg (int r, int mode) const;
    void    writeReg(int r, int mode, uint8_t v);

    // ── ALU / flag helpers (operate on st.a / st.f) ──────────────────
    void add8(uint8_t v, int carry);
    void sub8(uint8_t v, int carry);
    void and8(uint8_t v);
    void xor8(uint8_t v);
    void or8 (uint8_t v);
    void cp8 (uint8_t v);
    void aluDispatch(int op, uint8_t v);   // op 0..7 = ADD ADC SUB SBC AND XOR OR CP
    uint8_t inc8(uint8_t v);
    uint8_t dec8(uint8_t v);
    uint16_t add16(uint16_t dst, uint16_t src);          // ADD HL/IX/IY,rr
    void     adc16(uint16_t src);
    void     sbc16(uint16_t src);
    void daa();

    uint8_t rotShift(int op, uint8_t v);   // CB op 0..7 = RLC RRC RL RR SLA SRA SLL SRL
    void bitMem(int n, uint8_t v, uint8_t xyFrom);   // BIT n,(HL)/(IX+d)
    void bitReg(int n, uint8_t v);                   // BIT n,r

    // ── execution ────────────────────────────────────────────────────
    void execMain(uint8_t op, int mode);
    void execCB();                 // unprefixed CB page
    void execIndexedCB(int mode);  // DD CB d op / FD CB d op
    void execED();
    /// SCF / CCF bits 5 and 3. A DD/FD prefix is an instruction of its own.
    uint8_t scfCcfXY(int mode) const {
        const bool q0 = mode != MODE_HL || st.qClear();
        return uint8_t((st.a | (q0 ? st.f : 0)) & 0x28);
    }
    /// Fetch the displacement byte and form the (IX+d)/(IY+d) effective
    /// address (also latches it into WZ, as hardware does). MODE_HL → HL.
    uint16_t memEA(int mode);

    void serviceNmi();
    void serviceIrq();
};

} // namespace pom2

#endif // POM2_Z80_H
