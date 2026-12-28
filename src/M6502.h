// VERHILLE Arnaud 2026

// POM2 Apple II Emulator
// Copyright (C) 2012 John D. Corrado
// Copyright (C) 2000-2026 Verhille Arnaud
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA.

#ifndef M6502_H
#define M6502_H

#include "Memory.h"
#include "Opcode6502.h"

#include <atomic>

/// Per-instruction debug hook. Deliberately an interface declared HERE rather
/// than an include of Debugger.h: the CPU must not depend on the debugger, and
/// this way the dependency runs one way only (Debugger implements this).
///
/// Costs nothing when unset — `M6502::run` picks between two loops once per
/// call, so an un-armed hook is a branch per 4096-cycle chunk, not per
/// instruction. See Debugger.h.
class M6502;
class M6502DebugHook
{
public:
    virtual ~M6502DebugHook() = default;
    /// Called BEFORE the instruction at `pc` executes. Returning true halts
    /// the CPU with `pc` unchanged, so the instruction has not run and a
    /// later resume re-tries it.
    virtual bool onInstruction(uint16_t pc) = 0;
    /// Debugged loop only. State is AFTER the step. Never called for an
    /// instruction stopped before execution, nor for an interrupt entry.
    virtual void onStepCompleted(const M6502&, uint16_t, int) {}
    // Only the actual JSR handler sends this, after both return bytes went
    // to the hardware stack. The debugger commits it on retirement.
    virtual void onJsrPush() {}
    /// Debugged loop only: the step ENTERED an interrupt (IRQ/NMI) instead of
    /// executing the instruction at `interruptedPc`, which runs after RTI.
    /// `cycles` is the 7-cycle entry; the CPU's PC is the handler's first.
    /// Reported as a step it once was, the profiler counted a visit and 7
    /// cycles to an instruction that had not run, and history logged it.
    virtual void onInterruptEntered(const M6502&, uint16_t /*interruptedPc*/, int /*cycles*/) {}
    /// Debugged loop only. True while the steps offered are the 2-cycle IDLE
    /// steps of a halted CPU (KIL, STP, a WAI with no interrupt pending):
    /// the instruction at the PC is not executing again, so they are neither
    /// passes of a breakpoint there nor visits, history entries or trace
    /// lines. Called on a change only, and with false when the loop ends.
    /// `arrival`: the halting instruction left the PC somewhere NEW (WAI,
    /// STP — a KIL stays on itself), so the first idle offer is the first
    /// time that address is reached and a breakpoint there still counts.
    virtual void noteHaltedIdle(bool /*idle*/, bool /*arrival*/) {}
};

class M6502
{
public:
    /// Bits du registre P (éviter #define N,C,I,… qui cassent les en-têtes Windows).
    struct Status {
        static constexpr uint8_t N = 0x80;
        static constexpr uint8_t V = 0x40;
        static constexpr uint8_t B = 0x10;
        static constexpr uint8_t D = 0x08;
        static constexpr uint8_t I = 0x04;
        static constexpr uint8_t Z = 0x02;
        static constexpr uint8_t C = 0x01;
    };

    enum class CpuMode { NMOS, CMOS };

    M6502();
    M6502(Memory* mem);

    void start(void);
    void stop(void);
    void softReset(void);
    void hardReset(void);

    /// IRQ source identifiers for `setIrqLine()`. The 6502 IRQ pin is
    /// active-low and **wire-OR**'d on real hardware — any device pulling
    /// it asserts IRQ, and the line only releases once *every* device
    /// stops pulling. `setIrqLine()` maintains a 32-bit OR'd source mask
    /// so multiple cards can assert independently without one card's
    /// deassertion clobbering another card's still-pending IRQ.
    ///
    /// Slot N (1..7) reserves bit N. Source-level IDs above 7 cover
    /// motherboard interrupts. Bit 31 is the back-compat slot used by
    /// the legacy `setIRQ(int)` entry point.
    enum IrqSource : int {
        IRQ_SRC_SLOT1   = 1,
        IRQ_SRC_SLOT2   = 2,
        IRQ_SRC_SLOT3   = 3,
        IRQ_SRC_SLOT4   = 4,
        IRQ_SRC_SLOT5   = 5,
        IRQ_SRC_SLOT6   = 6,
        IRQ_SRC_SLOT7   = 7,
        IRQ_SRC_VBL     = 8,
        IRQ_SRC_LEGACY  = 31,
    };
    /// Set or clear one source's contribution to the IRQ line.
    /// Cards assert with their slot number (`slot_`). Idempotent.
    void setIrqLine(int sourceId, bool asserted);
    /// Wire-OR mask of currently asserted sources. Debug / test hook.
    uint32_t getIrqSourceMask() const { return irqSourceMask.load(std::memory_order_relaxed); }

    /// Legacy entry — equivalent to `setIrqLine(IRQ_SRC_LEGACY, state!=0)`.
    /// Kept so existing callers (and the Klaus harness, snapshot tools)
    /// still compile. Prefer `setIrqLine` for new code so deassertions
    /// don't drop other sources' IRQs.
    void setIRQ(int state);
    /// One /NMI edge, `cyclesAgo` cycles before the end of the cycles being
    /// published to the cards (0 = in the last); between two steps, as a
    /// test calls it, the default: in time for the next.
    void setNMI(int cyclesAgo = 1);
    void dumpPcTrace(const char* tag);

    /// Switch the dispatch table between NMOS 6502 and 65C02 (CMOS)
    /// behaviour at runtime. NMOS mode replaces every 65C02-only
    /// addition (STZ, BRA, INA/DEA, PHX/PHY/PLX/PLY, BIT #imm/zp,X/abs,X,
    /// TSB/TRB, JMP (abs,X), zp-indirect ORA/AND/EOR/ADC/STA/LDA/CMP/SBC,
    /// SMBn/RMBn/BBRn/BBSn, WAI/STP) with what the NMOS part decodes there:
    /// an undocumented NOP of the right length and timing, or — through
    /// installNmosUndocumented() (M6502_Undoc.cpp) — the undocumented opcode
    /// with its result (RMB/SMB/BBR/BBS → SLO…ISC, STZ → SHY/SHX, WAI/STP →
    /// SBX/DCP).
    /// `code 0xB2` and the other (zp)-mode opcodes that NMOS treats as
    /// `KIL` (halt) become Hang in NMOS mode — exactly what real silicon
    /// would do.
    ///
    /// This is the machine's OWN processor — configuration (profile +
    /// cpu_mode_override), which is what `getCpuMode` reports and what a
    /// snapshot compares. The core that actually executes can differ, see
    /// `setCmosSubstitute`.
    void    setCpuMode(CpuMode mode);
    CpuMode getCpuMode() const { return ownCpuMode; }

    /// A card that takes the bus away with its OWN 65C02 (the TransWarp)
    /// makes the program run on CMOS silicon whatever the motherboard
    /// carries: its firmware is 65C02 code, and on an NMOS table its `STZ
    /// $C072` ([C] ae_transwarp_1.4.bin $F146) decodes as SHY, so the boot never leaves the card's
    /// ROM. While set, dispatch is CMOS; clearing it restores the
    /// machine's own mode. `setCpuMode` keeps the substitute in force.
    void    setCmosSubstitute(bool on) { setSubstituteSource(cmosSubstitute_, on); }
    bool    cmosSubstitute() const { return cmosSubstitute_; }
    /// The second source of the same substitute, held apart from the card's
    /// so neither clears the other: a Zip Chip in the SOCKET is the CPU, and
    /// it is a 65C02 whatever the board was sold with ([B] ZIP CHIP Instruction
    /// Manual, 1987, Table 1 p. 18; ZipChip.h). Memory sets it from
    /// `CpuSocketAccelerator::runsOwn65C02` while the chip is decoded on
    /// this machine (Memory::syncSocketCpu). Dispatch is CMOS while either
    /// source is set, the machine's own mode once both are clear.
    void    setSocketCmos(bool on) { setSubstituteSource(socketCmos_, on); }
    bool    socketCmos() const { return socketCmos_; }
    /// The 65C02 Apple documents: the NCR65C02 ([B] IIc Technical Reference
    /// (1984), Appendix A, the NCR data sheet). It has neither the
    /// Rockwell bit instructions ($x7 RMB/SMB, $xF BBR/BBS) nor WDC's WAI /
    /// STP ($CB/$DB): "X3, X7, XB, XF: 1 byte, 1 cycle" — NOPs. [D] MAME (a plain
    /// W65C02, dw65c02.lst @ mame0289) and AppleWin (@ d3c98bae) agree. Set on the Apple's
    /// own CPU; card coprocessors keep the superset. A stray $DB used to
    /// halt the machine, and a $07 executed as data ate two bytes.
    void    setNcr65C02(bool on) { ncr_ = on; applyDispatch(substituted() ? CpuMode::CMOS : ownCpuMode); }
    bool    ncr65C02() const { return ncr_; }
    /// The core the program runs on right now — what a disassembler wants.
    CpuMode effectiveCpuMode() const { return cpuMode; }
    /// The instruction set `opcodeTable` dispatches right now, NCR included:
    /// the debugger's disassembler and assembler decode THIS, so a listing
    /// never shows RMB/BBR/WAI/STP the core runs as one-byte NOPs.
    /// `applyDispatch` builds the table from it.
    pom2::Cpu6502Set instructionSet() const
    {
        if (cpuMode != CpuMode::CMOS) return pom2::Cpu6502Set::Nmos6502;
        if (cmosSubstitute_) return pom2::Cpu6502Set::Rockwell65C02;   // the card has the bus
        return ncrDispatch() ? pom2::Cpu6502Set::Ncr65C02 : pom2::Cpu6502Set::Superset65C02;
    }

    /// Debug: when true, BRK logs a full CPU+stack dump + recent control-flow
    /// trace + bus state on every execution. Off by default. The `dumpPcTrace`
    /// ring buffer is always live (cheap) and can be dumped on demand.
    void setDebugBrkTrace(bool enabled) { debugBrkTrace = enabled; }
    bool getDebugBrkTrace() const { return debugBrkTrace; }
    uint16_t memReadAbsolute(uint16_t adr);
    uint16_t vectorRead(uint16_t adr);   // two bytes, one bus cycle each
    
    // Nouvelles méthodes pour l'exécution et l'affichage
    /// Attach (or detach, with nullptr) the per-instruction debug hook. The
    /// CPU keeps a bare pointer and never owns it; the hook must outlive the
    /// CPU or be detached first. Set and cleared under `stateMutex`, like
    /// every other piece of emulated state.
    void setDebugHook(M6502DebugHook* hook) { debugHook_ = hook; }
    M6502DebugHook* getDebugHook() const { return debugHook_; }

    void step(void);  // Exécuter une instruction
    /// Run until at least `maxCycles` 6502 cycles have elapsed (or `stop()`
    /// is called). Per-instruction granularity means we typically overshoot
    /// by up to 22 cycles (one step() can be an IRQ entry, on a
    /// 65C02 an NMI entry right after it, and the handler's first instruction); the actual cycle count is returned so callers pacing
    /// against a wallclock budget can deduct what was really consumed
    /// (otherwise the overshoot accumulates and the CPU runs faster than
    /// the nominal POM2_CPU_CLOCK_HZ rate).
    int run(int maxCycles);
    bool isRunning(void) const { return running; }
    
    // Accesseurs pour les registres (pour le débogueur)
    uint8_t getAccumulator(void) const { return accumulator; }
    uint8_t getXRegister(void) const { return xRegister; }
    uint8_t getYRegister(void) const { return yRegister; }
    uint8_t getStatusRegister(void) const { return statusRegister; }
    uint8_t getStackPointer(void) const { return stackPointer; }
    uint16_t getProgramCounter(void) const { return programCounter; }
    /// Jump the PC to an arbitrary address without going through RESET.
    /// Used by the debugger (Set PC), --run and program load, the AI server, the card CPUs, and the Klaus Dormann functional test harness (the test binary
    /// sets its reset vector to an error trap and expects callers to jump
    /// directly into $0400).
    void setProgramCounter(uint16_t pc) { programCounter = pc; }

    /// Register setters — used by snapshot restore (and the debugger) to
    /// reconstruct the exact CPU state. Without these the snapshot CPU
    /// section could only restore PC, leaving A/X/Y/P/SP stale on load.
    void setAccumulator(uint8_t v)    { accumulator    = v; }
    void setXRegister(uint8_t v)      { xRegister      = v; }
    void setYRegister(uint8_t v)      { yRegister      = v; }
    void setStatusRegister(uint8_t v) { statusRegister = v; irqPoll_ = IrqPoll::Live; }
    /// Whether the last debugged step only ENTERED an interrupt (see
    /// M6502DebugHook::onInterruptEntered); reading clears it.
    bool takeInterruptEntered() { const bool v = interruptEntered_; interruptEntered_ = false; return v; }
    /// One step as every DEBUGGED path takes it (run()'s debugged loop, the
    /// Step verb, Step Back's replay): an /NMI latched during an interrupt
    /// entry waits for the handler's first instruction, as on the fast path.
    /// Returns whether this step only entered an interrupt.
    bool stepDebugged();
    void setStackPointer(uint8_t v)   { stackPointer   = v; }
    /// STP ($DB, WDC 65C02) halt latch — guest-visible state that only
    /// RESET clears, so snapshot/rewind must carry it: restoring a
    /// pre-halt frame used to leave the machine frozen (live `halted`
    /// kept), and restoring a halted snapshot woke STP without RESET.
    bool isHalted() const   { return halted; }
    /// 0 running, 1 halted until RESET (STP, KIL), 2 waiting for an
    /// interrupt (WAI). What a snapshot saves: older readers see 2 as halted.
    uint8_t haltCode() const { return halted ? (waiting_ ? 2 : 1) : 0; }
    void setHaltCode(uint8_t c) { halted = c != 0; waiting_ = c == 2; }
    void setHalted(bool v)  { halted = v; if (!v) waiting_ = false; }
    /// The last instruction was a 65C02's one-cycle NOP: no interrupt begins
    /// here (M6502_Undoc.cpp). A snapshot saves it; a restore sets it once the
    /// cycle counter is the saved one.
    bool afterOneCycleNop() const;
    /// IRQ decision made before CLI, SEI or PLP changes I.
    enum class IrqPoll : uint8_t { Live, Masked, Accepted };
    IrqPoll irqPoll() const { return irqPoll_; }
    void setIrqPoll(IrqPoll poll) { irqPoll_ = poll; }
    void setAfterOneCycleNop(bool on);
    /// The /NMI edge latch: an edge taken, not yet serviced (`step()` takes
    /// it at the next instruction boundary). A snapshot saves it — /NMI is
    /// edge-triggered, so unlike /IRQ the line's level cannot bring it back.
    bool nmiPending() const { return NMI != 0; }
    /// …and held for one more instruction (setNMI).
    bool nmiHeld() const { return NMI != 0 && nmiHold_; }
    void setNmiPending(bool p, bool held = false)     // a restore: nothing stale
    { NMI = p ? 1 : 0; nmiHold_ = p && held; sequence_ = Sequence::None; }

    /// Cycles accumulated inside the *current* opcode (reset to 1 at the
    /// fetch by executeOpcode and incremented as the instruction runs).
    /// Memory::cycleCounter is updated only at the end of each step(), so
    /// `cycleCounter + getCurrentInstructionCycles()` is the best
    /// sub-instruction approximation of "absolute CPU cycle right now" —
    /// used by the speaker to timestamp $C030 toggles. The error is
    /// bounded by a single opcode (≤ 8 cycles, ~8 µs), well under one
    /// audio sample at 44 kHz.
    /// BETWEEN instructions it still holds the last instruction's total,
    /// which cycleCounter already includes: a caller there subtracts it
    /// (MockingboardCard::advanceCycles), and a bus master that advances
    /// the counter itself presents the same pair (SoftCardZ80::dmaRun).
    int getCurrentInstructionCycles() const { return cycles; }
    /// Zero the in-flight count while another bus master (the SoftCard's
    /// Z80) owns the bus; executeOpcode sets it back to 1 at the next fetch.
    void clearInFlightCycles() { cycles = 0; }
    /// A bus master standing in for the parked 6502 (the SoftCard Z80) puts
    /// its own access position here, so devices stamp the Z80's cycle.
    void setInFlightCycles(int c) { cycles = c; }

    /// Absolute CPU cycle count right now, including in-flight sub-
    /// instruction cycles. Equivalent to `memory->getCycleCounter() +
    /// getCurrentInstructionCycles()` — exposed here so slot peripherals
    /// can lazy-sync their timers on each MMIO access without taking a
    /// Memory back-pointer. Used by Mockingboard's 6522 VIA to advance
    /// T1/T2 up to "now" before a detection routine reads IFR. Implemented
    /// out-of-line in M6502.cpp because the inline body would need a full
    /// Memory definition (forward-declared here).
    uint64_t getCycleCountNow() const;

private:


private :

    Memory *memory;

    bool debugBrkTrace = false;   // see setDebugBrkTrace()
    uint8_t accumulator, xRegister, yRegister, statusRegister, stackPointer;
    int NMI = 0;
    /// OR'd contributions from every IRQ source registered via
    /// `setIrqLine()`. This IS the IRQ line: `step()` tests it directly.
    ///
    /// There used to be a derived `std::atomic<int> IRQ` mirroring
    /// `(irqSourceMask != 0)`, stored right after the mask's RMW. Two stores
    /// cannot be one atomic operation: an off-CPU-thread card (the SSC's TCP
    /// worker, the FujiNet relay) deasserting between another thread's
    /// fetch_or and its IRQ store published mask != 0 with IRQ == 0, and the
    /// line stayed dropped until the next update — a hung card. Deriving the
    /// line from the mask at the point of use removes the window entirely and
    /// costs the same single relaxed load on the hot path.
    ///
    /// Atomic because those off-CPU-thread callers run concurrently with the
    /// CPU thread's own setIrqLine() / per-step read. Relaxed makes the
    /// read-modify-write race-free; on x86 the hot-path load is a plain mov.
    std::atomic<uint32_t> irqSourceMask{0};
    uint16_t programCounter;
    uint16_t op;
    int tmp;
    int cycles;
    int running;


    void pushProgramCounter(void);
    void popProgramCounter(void);
    void interruptEntryReads();
    void discard(uint16_t addr);
    void indexDummyRead(uint16_t addr);
    uint16_t zeroPagePointer();
    void handleIRQ(void);
    void handleNMI(void);
    void Imp(void);
    void Imm(void);
    void Zero(void);
    uint8_t indexedZeroPage(uint8_t index);
    void ZeroX(void);
    void ZeroY(void);
    void Abs(void);
    void AbsX(void);
    void AbsY(void);
    void Ind(void);
    void IndZero(void);    // 65C02 (zp)
    void IndAbsX(void);    // 65C02 (abs,X) for JMP
    void IndZeroX(void);
    void IndZeroY(void);
    void Rel(void);
    void WAbsX(void);
    void RmwAbsX(void);   // 65C02 ASL/LSR/ROL/ROR abs,X (6c, +1 on page-cross)
    void WAbsY(void);
    void WIndZeroY(void);
    void setStatusRegisterNZ(unsigned char val);
    void LDA(void);
    void LDX(void);
    void LDY(void);
    void STA(void);
    void STX(void);
    void STY(void);
    void setFlagCarry(int val);
    void ADC(void);
    void setFlagBorrow(int val);
    void SBC(void);
    void CMP(void);
    void CPX(void);
    void CPY(void);
    void AND(void);
    void ORA(void);
    void EOR(void);
    void ASL(void);
    void ASL_A(void);
    void LSR(void);
    void LSR_A(void);
    void ROL(void);
    void ROL_A(void);
    void ROR(void);
    void ROR_A(void);
    void INC(void);
    void DEC(void);
    void INX(void);
    void INY(void);
    void DEX(void);
    void DEY(void);
    void BIT(void);
    void PHA(void);
    void PHP(void);
    void PLA(void);
    void PLP(void);
    void pullProcessorStatus();
    void BRK(void);
    void RTI(void);
    void JMP(void);
    void RTS(void);
    void JSR(void);
    void branch(void);
    void BNE(void);
    void BEQ(void);
    void BVC(void);
    void BVS(void);
    void BCC(void);
    void BCS(void);
    void BPL(void);
    void BMI(void);
    void TAX(void);
    void TXA(void);
    void TAY(void);
    void TYA(void);
    void TXS(void);
    void TSX(void);
    void CLC(void);
    void SEC(void);
    void CLI(void);
    void SEI(void);
    void CLV(void);
    void CLD(void);
    void SED(void);
    void NOP(void);
    // 65C02 instruction set additions. The original 6502 dispatched all
    // these opcodes to Unoff (no-op) or Hang (PC-- spin) — fine for clean
    // 6502 code, but it bricks 65C02-targeted ProDOS software (most IIe
    // Enhanced / IIc / IIc Plus games and shells).
    void BRA(void);          // $80 — branch always
    void STZ(void);          // $64/$74/$9C/$9E — store zero
    void INA(void);          // $1A — increment A
    void DEA(void);          // $3A — decrement A
    void PHX(void);          // $DA — push X
    void PHY(void);          // $5A — push Y
    void PLX(void);          // $FA — pull X
    void PLY(void);          // $7A — pull Y
    void BIT_imm(void);      // $89 — BIT #imm (only Z affected)
    void TSB(void);          // $04/$0C — test + set bits
    void TRB(void);          // $14/$1C — test + reset bits

    // Rockwell 65C02 SMBn / RMBn (set/reset bit n in zp), 2 bytes,
    // 5 cycles. Distinct opcodes per bit so the dispatch table can
    // call them directly. RMB0=0x07, RMB1=0x17, ..., RMB7=0x77.
    // SMB0=0x87, SMB1=0x97, ..., SMB7=0xF7 — the low half of the $x7
    // column RESETS, the high half SETS, as kCmosTable and
    // Disassembler6502 have it. (This comment had the two swapped.)
    template <int N> void SMBn(void);
    template <int N> void RMBn(void);

    // Rockwell 65C02 BBRn / BBSn (branch on bit reset/set in zp),
    // 3 bytes (opcode + zp + signed offset), 5 cycles + 1 if branch
    // taken (+1 more if page-crossed). BBR0=0x0F, ..., BBR7=0x7F.
    // BBS0=0x8F, ..., BBS7=0xFF.
    template <int N> void BBRn(void);
    template <int N> void BBSn(void);

    // WDC 65C02 WAI / STP (superset table only; the NCR part the Apple
    // runs decodes $CB/$DB as 1-cycle NOPs). WAI parks on the `halted`
    // latch with `waiting_` set until NMI or an IRQ line is asserted
    // ([B] WDC W65C816S data sheet § 7.13 p. 52 for the I=1 case — see
    // M6502.cpp; [D] MAME ow65c02.lst:875-881 @ mame0289, `wai_imp`;
    // MEMORY-004, 2026-10-24).
    // STP sets the sticky halted latch, ignoring IRQ/NMI until reset.
    void WAI(void);
    void STP(void);

    void Unoff(void);
    void Unoff1(void);
    void Unoff2(void);
    void Unoff3(void);
    void UnoffImm(void);    // 2-byte, 2-cycle undoc NOP #imm, on both parts
    void UnoffZpX(void);    // 2-byte, 4-cycle undoc NOP (zp,X)
    void UnoffAbs4(void);   // 3-byte, 4-cycle undoc NOP (abs) — reads the EA
    // M6502_Undoc.cpp — the undocumented NMOS opcodes, with their results.
    // One template per addressing mode; `Kind` is the operation.
    void installNmosUndocumented();
    void undocAt(int kind, uint16_t ea, uint16_t base, bool crossed);
    template <int Kind> void UndocZp();
    template <int Kind, bool Y> void UndocZpI();
    template <int Kind> void UndocAbs();
    template <int Kind, bool Y> void UndocAbsI();
    template <int Kind> void UndocIndX();
    template <int Kind> void UndocIndY();
    template <int Kind> void UndocImm();
    void adcValue(uint8_t value);   // ADC / SBC on a value already fetched
    void sbcValue(uint8_t value);
    void UnoffAbsX(void);   // 3-byte, 4+p-cycle undoc NOP (abs,X, NMOS)
    void Unoff5C(void);     // 3-byte, 8-cycle 65C02 oddball $5C
    void Hang(void);
    void executeOpcode(void);

    /// Per-instruction debug hook, or nullptr. See setDebugHook().
    M6502DebugHook* debugHook_ = nullptr;
    bool interruptEntered_ = false;   // debugged loop: see onInterruptEntered
    bool nmiHold_ = false;            // the latched /NMI waits one instruction (setNMI)
    /// The last BRK / IRQ / NMI sequence and the cycle it began on (setNMI).
    enum class Sequence : uint8_t { None, Brk, Irq, Nmi };
    Sequence sequence_ = Sequence::None;
    uint64_t sequenceAt_ = 0;
    static constexpr uint64_t kNoCycle = ~uint64_t{0};
    uint64_t oneCycleNopEnd_ = kNoCycle;
    IrqPoll irqPoll_ = IrqPoll::Live;
    uint16_t sequenceVector(Sequence kind);

    /// Emit the intermediate RMW bus cycle between the initial read and
    /// the modified-value write. [D] MAME @ mame0289: on NMOS (`om6502.lst:178-181`, asl_aba)
    /// it's a write of the *original* value; on CMOS (`ow65c02.lst:144-147`, asl_c_aba)
    /// it's a dummy read. Both dispatch through `softSwitchAccess`
    /// when the address is in $C000-$C07F, which is what makes
    /// `INC $C030` actually toggle the speaker twice on writes (vs
    /// once before this fix). The reset-arm of $C070 paddle latch
    /// similarly fires twice for `INC $C070`, etc.
    void rmwSecondBusCycle(uint16_t addr, uint8_t origValue);
    /// NMOS indexed-access dummy READ at the un-fixed address (low byte
    /// indexed, high byte not yet corrected). See the definition.
    void nmosIndexDummyRead(uint16_t base, uint16_t indexed, bool always);
    void cmosIndexedWriteDummyRead(uint16_t base, uint16_t indexed);

    struct OpcodeEntry {
        void (M6502::*addrMode)();
        void (M6502::*operation)();
    };
    // Master 65C02 table — the source of every applyDispatch() rebuild
    // (setCpuMode, setNcr65C02, setCmosSubstitute, setSocketCmos). The instance
    // `opcodeTable` is mutated in place for NMOS or NCR so the dispatch
    // loop stays a simple array lookup.
    static const OpcodeEntry kCmosTable[256];
    OpcodeEntry opcodeTable[256]{};
    CpuMode     cpuMode = CpuMode::CMOS;      // the core `opcodeTable` holds
    CpuMode     ownCpuMode = CpuMode::CMOS;   // the machine's own chip
    bool        cmosSubstitute_ = false;   // the TransWarp's (setCmosSubstitute)
    bool        socketCmos_ = false;       // a socket Zip Chip's (setSocketCmos)
    bool        ncr_ = false;   // see setNcr65C02
    bool        substituted() const { return cmosSubstitute_ || socketCmos_; }
    /// Sets one of the two sources; neither clears the other.
    void        setSubstituteSource(bool& source, bool on);
    /// A TransWarp's 65C02 is a ROCKWELL part: RMB/SMB/BBR/BBS run, $CB/$DB are
    /// 1-byte, 1-cycle NOPs. [A] Photo of a v1.4 board (mirrors.apple2.org.za,
    /// Interface Cards/Accelerators/AE TransWarp/Photos), chip "R65C02P4
    /// 11450-14 8825" and Rockwell's logo. [B] Sather, Understanding the Apple
    /// IIe, Tables 4.3/4.4 pp. 4-27/4-28 (page images): $X3 and $XB are NOPs in
    /// all 65C02s. [A] j3356, Applefritter comment 87407, also reports
    /// removing an R65C02P4 from a TransWarp. [F] Other revisions may carry
    /// another maker's part. [D] MAME transwarp.cpp:172 @ mame0289 seats a
    /// W65C02, no bit ops.
    /// The machine's own NCR part has neither the bit ops nor WAI/STP (all
    /// 1-byte NOPs), and a socket Zip Chip takes the same subset. [B] The manual says only
    /// "65C02 Processor Chip (rated to 4.0 megahertz)" (1987, Table 1 p. 18,
    /// page image). [F] Whether its core has the Rockwell bit instructions or
    /// WAI/STP is not known; settled by running RMB0 ($07) and STP ($DB) on a
    /// real Zip Chip.
    bool        ncrDispatch() const { return ncr_ || substituted(); }
    void        applyDispatch(CpuMode mode);

    /// Set by `STP` ($DB, superset table only), by an NMOS KIL (`Hang`) and by
    /// `WAI` (with `waiting_`). While set, `step()` skips opcode dispatch; for
    /// STP and KIL it skips IRQ/NMI service too and only `softReset()` /
    /// `hardReset()` (or a restore, `setHaltCode`) clear it, while a WAI is
    /// lifted by `step()` once NMI or an IRQ source is asserted. (STP as WDC and [D] MAME
    /// `ow65c02.lst:784-787` @ mame0289 (stp_imp), where STP is a `for(;;)` loop that only
    /// `reset_c` can exit). Previously POM2 parked PC and let NMI vector
    /// out, which woke STP spuriously.
    bool halted = false;
    bool waiting_ = false;   // WAI: `halted` until an interrupt line rises

public:
    /// The control-flow ring a BRK dump prints (M6502.cpp): per CPU.
    struct PcEdge { uint16_t from; uint16_t to; };
    static constexpr int kPcTraceSize = 256;
    /// The opt-in file trace and hang trap (POM2_TRACE_PC, POM2_TRACE_HANG)
    /// keep process-wide state and describe the APPLE's CPU: a card's own
    /// CPU turns them off for itself.
    void setDiagnostics(bool on) { diagnostics_ = on; }
private:
    PcEdge   pcTrace_[kPcTraceSize] = {};
    int      pcTraceIdx_ = 0;
    uint16_t prevPc_ = 0;
    bool     prevValid_ = false;
    bool     diagnostics_ = true;




};

#endif // M6502_H
