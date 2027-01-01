// VERHILLE Arnaud 2026

// POM2 Apple II Emulator
// Copyright (C) 2000-2026 Verhille Arnaud
// Copyright (C) 2012 John D. Corrado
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

#include "M6502.h"
#include "Logger.h"
#include "Memory.h"
#include "Utf8Path.h"
#include <utility>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <iomanip>

// Branch hint for the one place in this file that measurably needs it (the
// interrupt epilogue in `step()`). C++17 has no `[[unlikely]]` — that is
// C++20 — so this is `__builtin_expect` where it exists and nothing where it
// does not. Kept local: nothing else in POM2 has earned a hint yet, and a
// project-wide macro invites sprinkling them where they cost more than they
// save (docs/PERFORMANCE.md § 8).
#if defined(__GNUC__) || defined(__clang__)
#  define POM2_UNLIKELY(x) (__builtin_expect(!!(x), 0))
#else
#  define POM2_UNLIKELY(x) (x)
#endif

namespace {
// Shared switch with Memory.cpp: `POM2_TRACE_IIE_REBOOT=1` arms the
// $FA62 reset-entry trap below (mirrors the IIe paging + auto-INTCXROM
// traces emitted from Memory).
bool iieRebootTraceEnabled()
{
    static const bool e = []() {
        const char* env = std::getenv("POM2_TRACE_IIE_REBOOT");
        return env && env[0] != '\0' && env[0] != '0';
    }();
    return e;
}
}


M6502::M6502()
{
   memory = nullptr;
   statusRegister = 0x24;
   irqSourceMask = 0;
   NMI = 0;
   // Initialiser tous les registres
   accumulator = 0;
   xRegister = 0;
   yRegister = 0;
   stackPointer = 0xFF;
   programCounter = 0;
   cycles = 0;
   running = 0;
   setCpuMode(CpuMode::CMOS);
}

M6502::M6502(Memory * mem)
{
   statusRegister = 0x24;
   statusRegister |= M6502::Status::I; // Set interrupt disable flag
   irqSourceMask = 0;
   NMI = 0;
   memory = mem;
   // Initialiser tous les registres
   accumulator = 0;
   xRegister = 0;
   yRegister = 0;
   stackPointer = 0xFF;
   cycles = 0;
   running = 0;
   setCpuMode(CpuMode::CMOS);

   // Initialiser le program counter depuis le vecteur de reset
   // Si la mémoire est disponible, lire le vecteur, sinon utiliser 0xF800 (Monitor Apple II)
   if (memory != nullptr) {
       programCounter = memReadAbsolute(0xFFFC);
   } else {
       programCounter = 0xF800; // Apple II Monitor entry
   }
}

uint16_t M6502::memReadAbsolute(uint16_t adr)
{
  return (memory->memRead(adr) | memory->memRead((unsigned short)(adr + 1)) << 8);
}

// Two bus cycles, one per byte: an operand or a vector.
uint16_t M6502::vectorRead(uint16_t adr)
{
    const uint8_t lo = memory->memRead(adr);
    cycles++;
    const uint8_t hi = memory->memRead(static_cast<uint16_t>(adr + 1));
    cycles++;
    return static_cast<uint16_t>(lo | (hi << 8));
}

// One bus cycle per push and per pull, so accessCycle() readers (the bus
// watch) see each land on its own cycle (bug hunt 2026-11-07).
void M6502::pushProgramCounter(void)
{
    memory->memWrite((unsigned short)(stackPointer + 0x100), (unsigned char)(programCounter >> 8));
    stackPointer--;
    cycles++;
    memory->memWrite((unsigned short)(stackPointer + 0x100), (unsigned char)programCounter);
    stackPointer--;
    cycles++;
}

void M6502::popProgramCounter(void)
{
    // The high byte was pushed first, so pull the low byte first.
    stackPointer++;
    uint8_t lowByte = memory->memRead((unsigned short)(stackPointer + 0x100));
    cycles++;
    stackPointer++;
    uint8_t highByte = memory->memRead((unsigned short)(stackPointer + 0x100));
    cycles++;
    programCounter = lowByte | (highByte << 8);
}

// A read whose byte the processor drops. Nothing in RAM can tell, so a plain
// machine skips it there (Memory::readDiscarded). The 65C02 makes them too: [B]
// Sather IIe Table 4.3 p. 4-27 (image); [A] hoglet67/6502Decoder, both CMOS parts.
inline void M6502::discard(uint16_t addr)
{
    if (memory->discardedReadTells(addr)) memory->readDiscarded(addr);
}

void M6502::interruptEntryReads()
{
    // [B] MOS MCS6500 Hardware Manual, appendix A.5.4, [A] 6502Decoder: IRQ and NMI both
    // read the unadvanced PC twice before pushing PCH. MMIO sees both reads.
    discard(programCounter);
    ++cycles;
    discard(programCounter);
    ++cycles;
}

void M6502::handleIRQ(void)
{
    // [C] II Plus monitor $FA40 selects $03FE for IRQ or $03F0 for BRK using stacked P bit 4.
    interruptEntryReads();
    pushProgramCounter();
    memory->memWrite((unsigned short)(0x100 + stackPointer), (unsigned char)((statusRegister & ~0x10) | 0x20));
    stackPointer--;
    cycles++;
    statusRegister |= M6502::Status::I;
    // 65C02 clears D on interrupt entry. [B] NCR65C02, 1985 NCR Microelectronics Data Book p. 427 (page image):
    // "Initialized to binary mode (D=0) after reset and interrupts". NMOS leaves D untouched.
    if (cpuMode == CpuMode::CMOS) statusRegister &= ~M6502::Status::D;
    memory->noteInterruptEntry();
    programCounter = sequenceVector(Sequence::Irq);
}

// The end of a BRK or IRQ sequence (setNMI has the rule and its sources). One
// /NMI already waiting — the step before held it — takes the NMOS one here;
// one that falls during the sequence takes it when the cards are given these
// seven cycles.
uint16_t M6502::sequenceVector(Sequence kind)
{
    sequence_   = kind;
    sequenceAt_ = memory->getCycleCounter();
    if (NMI && cpuMode == CpuMode::NMOS) { NMI = 0; nmiHold_ = false; return vectorRead(0xFFFA); }
    return vectorRead(0xFFFE);
}

void M6502::handleNMI(void)
{
    sequence_   = Sequence::Nmi;
    sequenceAt_ = memory->getCycleCounter();
    interruptEntryReads();
    pushProgramCounter();
    memory->memWrite((unsigned short)(0x100 + stackPointer), (unsigned char)((statusRegister & ~0x10) | 0x20));
    stackPointer--;
    cycles++;
    statusRegister |= M6502::Status::I;
    if (cpuMode == CpuMode::CMOS) statusRegister &= ~M6502::Status::D;
    NMI = 0;
    memory->noteInterruptEntry();
    programCounter = vectorRead(0xFFFA);
}

void M6502::Imp(void)
{
    // [B] MOS MCS6500 Hardware Manual, appendix A: discarded operand fetch at T1.
    // [A] hoglet67/6502Decoder: an R65C02 and a 65C12 do the same (one read of
    //     175 264 unexplained). [B] Sather IIe Table 4.3 rows 1-2.
    // Only code run from $C0xx tells: AppleWin GH#728. [A] (by report, photograph) a real
    // ][+ takes an opcode and its two operands off the floating bus: GH#1549 (2026-12-17).
    discard(programCounter);
    cycles++;
}

void M6502::Imm(void)
{
    // Mode immédiat : op pointe vers l'adresse de la valeur immédiate
    // Ainsi memRead(op) retournera la valeur immédiate correctement
    op = programCounter++;
}

void M6502::Zero(void)
{
    op = memory->memRead(programCounter++);
    cycles++;
}

// [B] MOS MCS6500 Hardware Manual, appendix A: indexed zero-page modes
// read the unindexed address at T2, even if the index is zero.
uint8_t M6502::indexedZeroPage(uint8_t index)
{
    const uint8_t base = memory->memRead(programCounter++);
    ++cycles;
    discard(cpuMode == CpuMode::NMOS ? base : static_cast<uint16_t>(programCounter - 1));
    ++cycles;
    return static_cast<uint8_t>(base + index);
}

void M6502::ZeroX(void)
{
    op = indexedZeroPage(xRegister);
}

void M6502::ZeroY(void)
{
    op = indexedZeroPage(yRegister);
}

void M6502::Abs(void)
{
    op = vectorRead(programCounter);        // operand bytes at cycles 1-2
    programCounter += 2;
}

// NMOS indexed-access dummy READ. A 6502 adds the index to the LOW byte
// first and performs a real bus READ at that un-fixed address before it
// corrects the high byte (SingleStepTests/65x02 @ 2f6980a2 `6502/v1` bus traces:
// 9d/99/91/fe do it on EVERY access, bd/b9/b1 only when the page is
// crossed). Same class of hidden bus cycle as the RMW double-write that
// `rmwSecondBusCycle` already models, and it matters for the same reason:
// on an Apple II the un-fixed address can be a soft switch, so
// `STA $C030,X` clicks the speaker TWICE on a ][ / ][+ / unenhanced //e and
// a page-crossing `LDA $C0F0,X` touches $C030 on its way (bug hunt #8).
// [B] MCS6500 Hardware Manual (Jan. 1976, page images) has both readings: "ADH: BAH"
// for STA (zp),Y (A.3.6), "BAH + C", the corrected page, for STA/INC abs,X
// (A.3.4, A.4.4). [B] Sather IIe Table 4.1 p. 4-23 (page image): the un-fixed page,
// as in the 58 loads of [A] 6502Decoder that tell. 65C02: cmosIndexDummyRead below.
void M6502::nmosIndexDummyRead(uint16_t base, uint16_t indexed, bool always)
{
    if (cpuMode == CpuMode::CMOS) return;
    if (!always && (base & 0xFF00) == (indexed & 0xFF00)) return;
    // The dummy read is the bus cycle JUST BEFORE the real access ([D] SingleStepTests @ 2f6980a2
    // 6502 traces bd/9d/91/fe; MAME om6502.lst:1294-1300 @ mame0289). Every caller has
    // already advanced `cycles` to the real access, so step back one for it:
    // `STA $C08F,X` used to stamp its Q7H dummy and its latch-load write on
    // the same cycle, and the Disk II LSS saw no cycle between them.
    --cycles;
    indexDummyRead(static_cast<uint16_t>((base & 0xFF00) | (indexed & 0x00FF)));
    ++cycles;
}

// The byte is dropped, so the debugger and the heatmap do not see a read of
// the program's — except in $C0xx-$CFxx, where it works the switch or the
// card it names, and the person hunting it needs to see it.
void M6502::indexDummyRead(uint16_t addr)
{
    if (static_cast<uint16_t>(addr - 0xC000) < 0x1000) (void)memory->memRead(addr);
    else discard(addr);
}

// [A] 65C02 dummy read of abs,X and abs,Y. The 65C02 fixed the NMOS's read of the
// WRONG page, not the double access: a page crossing re-reads the operand's high byte,
// load, store or shift ([B] Sather IIe Table 4.3 rows 21, 24 p. 4-27, page image);
// without one, STA/STZ/INC/DEC abs,X and STA abs,Y READ the target. Read off
// two real-machine bus captures (hoglet67/6502Decoder test/beebr65c02 — a
// Rockwell R65C02 — and test/master — a 65C12): over ~2 900 STA abs,X/abs,Y
// with a low AAL the dummy cycle carries the target's old value, not AAH
// (e.g. `9D 04 01 | 0F | 09`, STA $0104,X reading $0F then writing $09).
// As Kent Dickey and Nick Westgate say ("Phantom reads on 6502, 65C02 and 65816",
// comp.sys.apple2.programmer 2020), and what mb-audit T263_1 needs on an enhanced
// //e: the "Willy Byte" read that clears a Mockingboard's T1 IRQ, `STA $C444,X`. SingleStepTests'
// 65C02 vectors show PC+2 there; they are generated from an emulator core,
// and this cycle is one of their known mismatches with silicon (cf. the
// JMP (a) report, TomHarte/CLK#1924). (zp),Y re-reads the pointer's high byte
// (zp+1; rows 27-28, both captures), which nothing can see: not emitted. The
// 6-cycle CMOS shifts (RmwAbsX, no crossing) have no cycle before the read.
void M6502::cmosIndexDummyRead(uint16_t base, uint16_t indexed, bool readsTarget)
{
    const bool crossed = (base & 0xFF00) != (indexed & 0xFF00);
    if (cpuMode != CpuMode::CMOS || !(crossed || readsTarget)) return;
    --cycles;                       // the bus cycle just before the access
    if (crossed) discard(static_cast<uint16_t>(programCounter - 1)); else indexDummyRead(indexed);
    ++cycles;
}

void M6502::AbsX(void)
{
    const uint16_t base = vectorRead(programCounter);
    programCounter += 2;
    op = base + xRegister;
    if ((base & 0xFF00) != (op & 0xFF00)) cycles++;
    nmosIndexDummyRead(base, op, /*always=*/false);
    cmosIndexDummyRead(base, op, /*readsTarget=*/false);
}

void M6502::AbsY(void)
{
    const uint16_t base = vectorRead(programCounter);
    programCounter += 2;
    op = base + yRegister;
    if ((base & 0xFF00) != (op & 0xFF00)) cycles++;
    nmosIndexDummyRead(base, op, /*always=*/false);
    cmosIndexDummyRead(base, op, /*readsTarget=*/false);
}

void M6502::Ind(void)
{
    // [B] WDC W65C02S datasheet, Table 7-1: for JMP ($xxFF), NMOS fetches the
    // high byte from $xx00, W65C02S from the next page. Table 4-1 p. 20 (text),
    // row 5: 5 cycles on the NMOS part, 6 on the W65C02S, whatever the address.
    const uint16_t ptr = vectorRead(programCounter);   // cycles 1-2
    programCounter += 2;
    const uint8_t lo = static_cast<uint8_t>(ptr);
    const uint16_t hi = ptr & 0xFF00;
    uint16_t ptrLo;
    uint16_t ptrHi;
    if (cpuMode == CpuMode::CMOS) {
        ptrLo = (uint16_t)(hi | lo);
        ptrHi = (uint16_t)(ptrLo + 1);  // linear, carries into hi byte
        // T3 re-reads the HIGH operand byte. [A] The IndAbsX captures: 31 787 of 31 787.
        discard(static_cast<uint16_t>(programCounter - 1)); cycles++;   // 6 total
    } else {
        ptrLo = (uint16_t)(hi | lo);
        ptrHi = (uint16_t)(hi | ((lo + 1) & 0xFF));  // NMOS page-wrap bug
    }
    op  = memory->memRead(ptrLo);
    cycles++;
    op |= (uint16_t)memory->memRead(ptrHi) << 8;
    cycles++;                           // NMOS 5 / CMOS 6 with the fetch
}

void M6502::IndZeroX(void)
{
    // [B] MOS Hardware Manual, indexed indirect addressing: T3/T4
    // fetch the two pointer bytes, wrapping within page zero.
    const uint8_t zp = indexedZeroPage(xRegister);
    op = memory->memRead(zp);
    ++cycles;
    op |= static_cast<uint16_t>(memory->memRead(static_cast<uint8_t>(zp + 1))) << 8;
    ++cycles;
}

// 65C02 zero-page indirect (zp). Same as (zp,X) without the X offset.
void M6502::IndZero(void)
{
    op = zeroPagePointer();
}

// [B] WDC W65C02S, Absolute Indexed Indirect: X indexes the pointer.
void M6502::IndAbsX(void)
{
    const uint16_t operand = programCounter;
    const uint16_t base = vectorRead(operand);
    programCounter += 2;
    // [A] hoglet67/6502Decoder, captures of a Rockwell R65C02P2 and a BBC 65C12:
    // T3 re-reads the HIGH operand byte. [B] Apple's NCR part too: Sather,
    // Understanding the Apple IIe, Table 4.3 row 32 p. 4-27 (page image).
    discard(static_cast<uint16_t>(operand + 1));
    ++cycles;
    op = vectorRead(static_cast<uint16_t>(base + xRegister));
}

// The operand byte and the two pointer bytes it names, wrapping inside page
// zero, one bus cycle each.
uint16_t M6502::zeroPagePointer()
{
    const uint8_t zp = memory->memRead(programCounter++);
    ++cycles;
    const uint8_t lo = memory->memRead(zp);
    ++cycles;
    const uint8_t hi = memory->memRead(static_cast<uint8_t>(zp + 1));
    ++cycles;
    return static_cast<uint16_t>(lo | (hi << 8));
}

void M6502::IndZeroY(void)
{
    const uint16_t base = zeroPagePointer();
    op = base + yRegister;
    if ((base & 0xFF00) != (op & 0xFF00))
        cycles++;
    nmosIndexDummyRead(base, op, /*always=*/false);
}

void M6502::Rel(void)
{
    uint8_t offset = memory->memRead(programCounter++);
    if (offset & 0x80)
        op = (programCounter + offset - 256) & 0xFFFF;
    else
        op = (programCounter + offset) & 0xFFFF;
    cycles++;
}

void M6502::WAbsX(void)
{
    const uint16_t base = vectorRead(programCounter);
    programCounter += 2;
    op = base + xRegister;
    cycles++;
    nmosIndexDummyRead(base, op, /*always=*/true);
    cmosIndexDummyRead(base, op, /*readsTarget=*/true);
}

// abs,X for the 65C02 RMW shift/rotate ops (ASL/LSR/ROL/ROR). On the 65C02
// these take 6 cycles, 7 only when the index crosses a page (6502.org: "On
// the 65C02 they take 6 cycles when a page boundary is not crossed"); NMOS
// takes the fixed 7. INC/DEC abs,X always take 7 on BOTH CPUs, so those keep
// the fixed-max WAbsX path. [A] Timed on real chips (6502.org forum t=243: GTE and
// Rockwell 2004, WDC W65C02S and R65C02P4 2015). [B] WDC Table 7-1, GTE, NCR and
// Apple's //c and //e Tech. Ref. Table A-1 print 6 for INC/DEC: the measurement wins.
// [A] hoglet67/6502Decoder: 3932 INC on a 65C12, 3849 INC and 17 DEC on an R65C02P2, 7 each.
// [F] The NCR part (Sather's Table 4.4 says 6, for Rockwell's too): INC against ROL abs,X.
void M6502::RmwAbsX(void)
{
    const uint16_t base = vectorRead(programCounter);
    programCounter += 2;
    op = base + xRegister;
    if (cpuMode != CpuMode::CMOS || (base & 0xFF00) != (op & 0xFF00)) cycles++;
    nmosIndexDummyRead(base, op, /*always=*/true);
    cmosIndexDummyRead(base, op, /*readsTarget=*/false);
}

void M6502::WAbsY(void)
{
    const uint16_t base = vectorRead(programCounter);
    programCounter += 2;
    op = base + yRegister;
    cycles++;
    nmosIndexDummyRead(base, op, /*always=*/true);
    cmosIndexDummyRead(base, op, /*readsTarget=*/true);
}

void M6502::WIndZeroY(void)
{
    const uint16_t base = zeroPagePointer();
    op = base + yRegister;
    cycles++;
    nmosIndexDummyRead(base, op, /*always=*/true);
}

void M6502::setStatusRegisterNZ(uint8_t val)
{
    if (val & 0x80)
        statusRegister |= M6502::Status::N;
    else
        statusRegister &= ~M6502::Status::N;

    if (!val)
        statusRegister |= M6502::Status::Z;
    else
        statusRegister &= ~M6502::Status::Z;
}

void M6502::LDA(void)
{
    accumulator = memory->memRead(op);
    setStatusRegisterNZ(accumulator);
    cycles++;
}

void M6502::LDX(void)
{
  xRegister = memory->memRead(op);
    setStatusRegisterNZ(xRegister);
    cycles++;
}

void M6502::LDY(void)
{
    yRegister = memory->memRead(op);
    setStatusRegisterNZ(yRegister);
    cycles++;
}

void M6502::STA(void)
{
memory->memWrite(op, accumulator);
    cycles++;
}

void M6502::STX(void)
{
memory->memWrite(op, xRegister);
    cycles++;
}

void M6502::STY(void)
{
memory->memWrite(op, yRegister);
    cycles++;
}

void M6502::setFlagCarry(int val)
{
    if (val & 0x100)
        statusRegister |= M6502::Status::C;
    else
        statusRegister &= ~M6502::Status::C;
}

void M6502::ADC(void) { const uint8_t v = memory->memRead(op); cycles++; adcValue(v); }
// The arithmetic on a fetched value: RRA (M6502_Undoc.cpp) adds the byte it
// rotated without reading the address a second time.
void M6502::adcValue(uint8_t Op2)
{
 uint8_t Op1 = accumulator;
    // Carry-in captured before any flag math overwrites C below — the CMOS
    // decimal-mode V recomputation needs it after C has been clobbered with
    // the BCD carry-out.
    const int carryIn = (statusRegister & M6502::Status::C) ? 1 : 0;

    if (statusRegister & M6502::Status::D)
    {
    if (!((Op1 + Op2 + (statusRegister & M6502::Status::C ? 1 : 0)) & 0xFF))
       statusRegister |= M6502::Status::Z;
     else
    statusRegister &= ~M6502::Status::Z;

   tmp = (Op1 & 0x0F) + (Op2 & 0x0F) + (statusRegister & M6502::Status::C ? 1 : 0);
        // Low-nibble BCD correction. The naive `tmp + 6` overflows into bit 5
        // when the *unadjusted* low sum reaches $1A-$1F (only possible with an
        // invalid BCD operand digit), so `accumulator & 0xF0` below would feed
        // $20 into the high nibble instead of the single $10 carry — inflating
        // the result by $10 (Tom Harte `6502/v1/69` invalid-BCD vectors). Real
        // silicon re-packs the nibble: `((sum + 6) & 0x0F) + 0x10`. For valid
        // BCD (low sum ≤ $13) this is identical to `tmp + 6`, so no behaviour
        // change for real software — only invalid-digit edge cases are fixed.
        accumulator = tmp < 0x0A ? tmp : ((tmp + 6) & 0x0F) + 0x10;
 // BCD low→high carry lives in bit 4 of the adjusted accumulator after the +6.
 // Reading it from `tmp` instead drops the carry whenever the unadjusted sum is in $0A-$0F.
 tmp = (Op1 & 0xF0) + (Op2 & 0xF0) + (accumulator & 0xF0);

        if (tmp & 0x80)
            statusRegister |= M6502::Status::N;
        else
            statusRegister &= ~M6502::Status::N;

 // V flag in BCD mode is undefined on NMOS 6502; this matches real hardware behavior
 if (((Op1 ^ tmp) & ~(Op1 ^ Op2)) & 0x80)
      statusRegister |= M6502::Status::V;
 else
    statusRegister &= ~M6502::Status::V;

        tmp = (accumulator & 0x0F) | (tmp < 0xA0 ? tmp : tmp + 0x60);

        // Decimal carry-out = "corrected sum ≥ $100". The high-nibble +$60
        // BCD fix can push an invalid-BCD sum past $1FF (e.g. $F? + $E? lands
        // the carry in bit 9, not bit 8), so the old `tmp & 0x100` bit-test
        // dropped the carry there. `tmp >= 0x100` is the architectural rule and
        // is identical for valid BCD (corrected sum ≤ $190 < $200). Tom Harte
        // `6502/v1/69` invalid-BCD carry vectors.
        if (tmp >= 0x100)
            statusRegister |= M6502::Status::C;
        else
            statusRegister &= ~M6502::Status::C;

        accumulator = tmp & 0xFF;
        // NMOS leaves N/Z from the intermediate binary sum set above.
        if (cpuMode == CpuMode::CMOS) {
            // 65C02 decimal ADC recomputes N and Z from the final adjusted
            // accumulator and burns 1 extra cycle. V is the high-nibble-sum
            // overflow already latched above, NOT the binary one.
            // [A] hoglet67/6502Decoder, clark_bcd_full captures of a Rockwell
            // R65C02P2 and a BBC Master's 65C12, replayed through this core:
            // A, N, V, Z, C and the extra cycle agree for all 131072 (A,
            // operand, carry), here and in SBC. [F] The //e's NCR part.
            setStatusRegisterNZ(accumulator);
            (void)carryIn;
            // The extra cycle reads the PC: [B] Sather IIe Table 4.3 p. 4-27, its "D"
            // cycles (page image). The captures above agree by inference: no address bus.
            discard(programCounter);
            cycles++;
        }
    }
    else
    {
        tmp = Op1 + Op2 + (statusRegister & M6502::Status::C ? 1 : 0);
        accumulator = tmp & 0xFF;

        if (((Op1 ^ accumulator) & ~(Op1 ^ Op2)) & 0x80)
            statusRegister |= M6502::Status::V;
        else
            statusRegister &= ~M6502::Status::V;

        setFlagCarry(tmp);
        setStatusRegisterNZ(accumulator);
    }
}

void M6502::setFlagBorrow(int val)
{
    if (!(val & 0x100))
        statusRegister |= M6502::Status::C;
    else
        statusRegister &= ~M6502::Status::C;
}

void M6502::SBC(void) { const uint8_t v = memory->memRead(op); cycles++; sbcValue(v); }
void M6502::sbcValue(uint8_t Op2)   // ISC / USBC: see adcValue
{
uint8_t Op1 = accumulator;

    if (statusRegister & M6502::Status::D)
    {
        const int borrow = (statusRegister & M6502::Status::C) ? 0 : 1;
        if (cpuMode == CpuMode::CMOS) {
            // 65C02 decimal SBC. [A] The captures adcValue names: Rockwell's part
            // and the 65C12 both do it. [D] MAME `w65c02.cpp:28-46 @ mame0289`
            // (do_sbc_cd): "SBC allows interdigit carry from decimal
            // adjustment on 65C02". The CMOS part packs
            // BOTH nibble differences first and only then applies the `-6` /
            // `-$60` decimal adjustments to the whole byte, so a low-nibble
            // `-6` can borrow up into the high nibble. The NMOS part corrects
            // each nibble in isolation and never propagates that borrow —
            // hence the separate branches. Divergence is confined to invalid
            // BCD digits (valid-BCD operands never underflow past -$0A), so
            // no correct-software behaviour changes; it takes
            // `wdc65c02/v1/{e1,e5,e9,ed,f1,f2,f5,f9,fd}` from ~96.5% to 100%.
            const uint8_t al = static_cast<uint8_t>((Op1 & 0x0F) - (Op2 & 0x0F) - borrow);
            const uint8_t ah = static_cast<uint8_t>((Op1 >> 4) - (Op2 >> 4) -
                                                   (static_cast<int8_t>(al) < 0 ? 1 : 0));
            uint8_t res = static_cast<uint8_t>((ah << 4) | (al & 0x0F));
            if (static_cast<int8_t>(al) < 0) res = static_cast<uint8_t>(res - 0x06);
            if (static_cast<int8_t>(ah) < 0) res = static_cast<uint8_t>(res - 0x60);
            accumulator = res;
        } else {
            tmp = (Op1 & 0x0F) - (Op2 & 0x0F) - borrow;
            // Low-nibble BCD borrow correction. The naive `tmp - 6` leaves the
            // low-nibble result un-repacked, so its bit 4 (the borrow that the
            // high-nibble subtraction below reads via `accumulator & 0x10`) lands
            // wrong whenever the unadjusted low difference underflows past -$0A
            // (only reachable with an invalid BCD digit) — dropping the borrow and
            // inflating the result by $10 (Tom Harte `6502/v1/e9` invalid-BCD
            // vectors). Silicon re-packs as `((diff - 6) & 0x0F) - 0x10`, which is
            // bit-identical to `tmp - 6` for valid BCD (low diff ≥ -$0A) — so real
            // software is unaffected; only invalid-digit edge cases are fixed.
            accumulator = !(tmp & 0x10) ? tmp : ((tmp - 6) & 0x0F) - 0x10;
            tmp = (Op1 & 0xF0) - (Op2 & 0xF0) - (accumulator & 0x10);
            accumulator = (accumulator & 0x0F) | (!(tmp & 0x100) ? tmp : tmp - 0x60);
        }
     tmp = Op1 - Op2 - borrow;
        setFlagBorrow(tmp);
        // NMOS: V undefined in BCD; N/Z from binary intermediate
        // `tmp`. CMOS: N/Z recomputed from final adjusted accumulator
        // + V also valid + 1 extra cycle ([D] MAME `ow65c02.lst:11-14` @ mame0289,
        // sbc_c_aba mirrors adc_c_aba).
        if (cpuMode == CpuMode::CMOS) {
            setStatusRegisterNZ(accumulator);
            // V on CMOS SBC is the binary-difference overflow (valid in decimal
            // mode just as in binary) — same expression MAME's do_sbc_cd uses,
            // and identical to the C it derives from `diff & 0xff00`. The
            // decimal *result* follows the interdigit-carry rule (the CMOS
            // branch above). See DEV.md § Tom Harte.
            if (((Op1 ^ Op2) & (Op1 ^ (uint8_t)tmp)) & 0x80)
                statusRegister |= M6502::Status::V;
            else
                statusRegister &= ~M6502::Status::V;
            discard(programCounter);   // as adcValue
            cycles++;
        } else {
            setStatusRegisterNZ((uint8_t)tmp);
            // NMOS decimal SBC: "undefined" V is in fact deterministic —
            // real silicon derives it from the binary difference, exactly
            // like binary mode ([D] MAME `m6502.cpp:263-283 @ mame0289` `do_sbc_d` sets F_V from
            // `(A^val) & (A^diff) & 0x80` unconditionally). The NMOS
            // decimal ADC branch above already does this; leaving V stale
            // here was an oversight, not a modelling choice.
            if (((Op1 ^ Op2) & (Op1 ^ (uint8_t)tmp)) & 0x80)
                statusRegister |= M6502::Status::V;
            else
                statusRegister &= ~M6502::Status::V;
        }
    }
    else
    {
      tmp = Op1 - Op2 - (statusRegister & M6502::Status::C ? 0 : 1);
        accumulator = tmp & 0xFF;

      if (((Op1 ^ Op2) & (Op1 ^ accumulator)) & 0x80)
            statusRegister |= M6502::Status::V;
       else
            statusRegister &= ~M6502::Status::V;

        setFlagBorrow(tmp);
        setStatusRegisterNZ(accumulator);
    }
}

void M6502::CMP(void)
{
 tmp = accumulator - memory->memRead(op);
    cycles++;
    setFlagBorrow(tmp);
    setStatusRegisterNZ((uint8_t)tmp);
}

void M6502::CPX(void)
{
  tmp = xRegister - memory->memRead(op);
    cycles++;
    setFlagBorrow(tmp);
    setStatusRegisterNZ((uint8_t)tmp);
}

void M6502::CPY(void)
{
    tmp = yRegister - memory->memRead(op);
    cycles++;
    setFlagBorrow(tmp);
    setStatusRegisterNZ((uint8_t)tmp);
}

void M6502::AND(void)
{
 accumulator &= memory->memRead(op);
    cycles++;
    setStatusRegisterNZ(accumulator);
}

void M6502::ORA(void)
{
    accumulator |= memory->memRead(op);
    cycles++;
    setStatusRegisterNZ(accumulator);
}

void M6502::EOR(void)
{
   accumulator ^= memory->memRead(op);
    cycles++;
    setStatusRegisterNZ(accumulator);
}

void M6502::rmwSecondBusCycle(uint16_t addr, uint8_t origValue)
{
    if (cpuMode == CpuMode::CMOS) {
        // CMOS: dummy read of the same address. softSwitchAccess will
        // toggle on the read just like on a write.
        (void)memory->memRead(addr);
    } else {
        // NMOS: explicit write of the original value back to the bus.
        memory->memWrite(addr, origValue);
    }
}

void M6502::ASL(void)
{
    const uint8_t orig = memory->memRead(op);
    // RMW bus pattern. [A] hoglet67/6502Decoder captures: a 6502 WRITES the
    // original back, an R65C02 and a 65C12 READ it again. [B] Sather IIe Tables
    // 4.1 and 4.3 (page images); MCS6500 Hardware Manual A.4.4 T5. Both cases dispatch the
    // intermediate cycle through `softSwitchAccess` when `op` is in
    // $C000-$C07F, so `INC $C030` / `ROL $C030` toggle the speaker
    // twice on writes, paddle resets fire twice on $C070, etc.
    cycles++;                       // the second bus cycle lands on k+1
    rmwSecondBusCycle(op, orig);
    cycles++;                       // ...and the write on k+2

    if (orig & 0x80) statusRegister |= M6502::Status::C;
    else             statusRegister &= ~M6502::Status::C;

    uint8_t val = static_cast<uint8_t>(orig << 1);
    setStatusRegisterNZ(val);
    memory->memWrite(op, val);
    cycles += 1;
}

void M6502::ASL_A(void)
{
    tmp = accumulator << 1;
    accumulator = tmp & 0xFF;
    setFlagCarry(tmp);
    setStatusRegisterNZ(accumulator);
}

void M6502::LSR(void)
{
    const uint8_t orig = memory->memRead(op);
    cycles++;                       // the second bus cycle lands on k+1
    rmwSecondBusCycle(op, orig);
    cycles++;                       // ...and the write on k+2

    if (orig & 1) statusRegister |= M6502::Status::C;
    else          statusRegister &= ~M6502::Status::C;

    uint8_t val = static_cast<uint8_t>(orig >> 1);
    setStatusRegisterNZ(val);
    memory->memWrite(op, val);
    cycles += 1;
}

void M6502::LSR_A(void)
{
    if (accumulator & 1)
        statusRegister |= M6502::Status::C;
    else
        statusRegister &= ~M6502::Status::C;

    accumulator >>= 1;
    setStatusRegisterNZ(accumulator);
}

void M6502::ROL(void)
{
    const uint8_t orig = memory->memRead(op);
    cycles++;                       // the second bus cycle lands on k+1
    rmwSecondBusCycle(op, orig);
    cycles++;                       // ...and the write on k+2
    const uint8_t newCarry = orig & 0x80;
    uint8_t val = static_cast<uint8_t>(
        (orig << 1) | (statusRegister & M6502::Status::C ? 1 : 0));

    if (newCarry) statusRegister |= M6502::Status::C;
    else          statusRegister &= ~M6502::Status::C;

    setStatusRegisterNZ(val);
    memory->memWrite(op, val);
    cycles += 1;
}

void M6502::ROL_A(void)
{
    tmp = (accumulator << 1) | (statusRegister & M6502::Status::C ? 1 : 0);
    accumulator = tmp & 0xFF;
    setFlagCarry(tmp);
    setStatusRegisterNZ(accumulator);
}

void M6502::ROR(void)
{
    const uint8_t orig = memory->memRead(op);
    cycles++;                       // the second bus cycle lands on k+1
    rmwSecondBusCycle(op, orig);
    cycles++;                       // ...and the write on k+2
    const int newCarry = orig & 1;
    uint8_t val = static_cast<uint8_t>(
        (orig >> 1) | (statusRegister & M6502::Status::C ? 0x80 : 0));

    if (newCarry) statusRegister |= M6502::Status::C;
    else          statusRegister &= ~M6502::Status::C;

    setStatusRegisterNZ(val);
    memory->memWrite(op, val);
    cycles += 1;
}

void M6502::ROR_A(void)
{
    tmp = accumulator | (statusRegister & M6502::Status::C ? 0x100 : 0);

    if (accumulator & 1)
        statusRegister |= M6502::Status::C;
    else
        statusRegister &= ~M6502::Status::C;

    accumulator = tmp >> 1;
    setStatusRegisterNZ(accumulator);
}

void M6502::INC(void)
{
    const uint8_t orig = memory->memRead(op);
    cycles++;                       // the second bus cycle lands on k+1
    rmwSecondBusCycle(op, orig);
    cycles++;                       // ...and the write on k+2
    uint8_t val = static_cast<uint8_t>(orig + 1);
    setStatusRegisterNZ(val);
    memory->memWrite(op, val);
    cycles += 1;     // RMW: read + dummy (rmwSecondBusCycle) + write — was
                     // 2, undercounting the dummy cycle that ASL/LSR/ROL/
                     // ROR/TSB/TRB already charge. The 1-cycle shortfall
                     // drifted disk timing on tight RWTS loops (Mr. Robot
                     // 4am boot). [B] Sather IIe Table 4.1: INC mem = 5/6/6/7
                     // (zp/abs/zp,X/abs,X); [A] 6502Decoder, all but zp,X.
}

void M6502::DEC(void)
{
    const uint8_t orig = memory->memRead(op);
    cycles++;                       // the second bus cycle lands on k+1
    rmwSecondBusCycle(op, orig);
    cycles++;                       // ...and the write on k+2
    uint8_t val = static_cast<uint8_t>(orig - 1);
    setStatusRegisterNZ(val);
    memory->memWrite(op, val);
    cycles += 1;     // RMW: read + dummy + write (see INC) — fixes the
                     // 1-cycle undercount that broke Mr. Robot's boot.
}

void M6502::INX(void)
{
    xRegister++;
    setStatusRegisterNZ(xRegister);
}

void M6502::INY(void)
{
    yRegister++;
    setStatusRegisterNZ(yRegister);
}

void M6502::DEX(void)
{
    xRegister--;
    setStatusRegisterNZ(xRegister);
}

void M6502::DEY(void)
{
    yRegister--;
    setStatusRegisterNZ(yRegister);
}

void M6502::BIT(void)
{
    uint8_t val = memory->memRead(op);

    if (val & 0x40)
        statusRegister |= M6502::Status::V;
    else
        statusRegister &= ~M6502::Status::V;

    if (val & 0x80)
        statusRegister |= M6502::Status::N;
    else
        statusRegister &= ~M6502::Status::N;

    if (!(val & accumulator))
        statusRegister |= M6502::Status::Z;
    else
        statusRegister &= ~M6502::Status::Z;

    cycles++;
}

void M6502::PHA(void)
{
memory->memWrite((uint16_t)(0x100 + stackPointer), accumulator);
    stackPointer--;
    cycles++;
}

void M6502::PHP(void)
{
    // PHP pushes P with the B flag (bit 4) and the "always-1" unused bit
    // (bit 5) both set. These two bits don't physically exist as flags in
    // the CPU — they're synthesised only when the status byte is pushed to
    // the stack by PHP or BRK. IRQ/NMI handlers push bit 5 set and bit 4
    // cleared instead; see handleIRQ / handleNMI.
    memory->memWrite((uint16_t)(0x100 + stackPointer),
                     statusRegister | M6502::Status::B | 0x20);
    stackPointer--;
    cycles++;
}

void M6502::PLA(void)
{
    // [B] MOS MCS6500 Hardware Manual A.5.2: T2 reads the old stack slot.
    discard(static_cast<uint16_t>(0x100 + stackPointer));
    stackPointer++;
    cycles++;
    accumulator = memory->memRead((uint16_t)(stackPointer + 0x100));
    setStatusRegisterNZ(accumulator);
    cycles++;
}

void M6502::PLP(void)
{
    const uint8_t before = statusRegister;
    const bool irq = !(before & Status::I) && getIrqSourceMask() != 0;
    pullProcessorStatus();
    if ((before ^ statusRegister) & Status::I)
        irqPoll_ = irq ? IrqPoll::Accepted : IrqPoll::Masked;
}

void M6502::pullProcessorStatus()
{
    // [B] MOS A.5.2 (PLP), A.5.5 (RTI): same discarded T2 read as PLA.
    discard(static_cast<uint16_t>(0x100 + stackPointer));
    stackPointer++;
    // [A] visual6502 "6502 BRK and B bit" (Wayback 2021-04-05): PLP/RTI
    // leave B alone, PHP/BRK push 1. [D] MAME om6502.lst `plp_imp`
    // (:1068 @ mame0289), `rti_imp` (:1174 @ mame0289): `read(m_SP) | (F_B|F_E)` — U=B=1
    // on every pop, this core's encoding of the same thing.
    cycles++;
    statusRegister = memory->memRead((uint16_t)(stackPointer + 0x100)) | 0x30;
    cycles++;
}

void M6502::BRK(void)
{
    // Optional diagnostic — dumps CPU state + recent control-flow transfers
    // when BRK fires. Off by default; enable via setDebugBrkTrace(true) from
    // the UI/debug console when you need to trace an unexpected reset loop.
    // programCounter here still points at the byte AFTER the $00 opcode, so
    // the BRK opcode itself is at PC-1.
    if (debugBrkTrace) {
        std::ostringstream oss;
        oss << std::hex << std::uppercase << std::setfill('0');
        oss << "BRK PC=$" << std::setw(4) << static_cast<int>(programCounter - 1)
            << " A=" << std::setw(2) << static_cast<int>(accumulator)
            << " X=" << std::setw(2) << static_cast<int>(xRegister)
            << " Y=" << std::setw(2) << static_cast<int>(yRegister)
            << " SP=" << std::setw(2) << static_cast<int>(stackPointer)
            << " stack(next 6):";
        for (int i = 1; i <= 6; ++i) {
            uint8_t sp = static_cast<uint8_t>(stackPointer + i);
            oss << " " << std::setw(2)
                << static_cast<int>(memory->memRead(0x100 + sp));
        }
        pom2::log().warn("CPU", oss.str());
        dumpPcTrace("BRK trace");
        pom2::log().warn("CPU", "bus state:" + memory->busStateSummary());
    }
    // BRK is a 2-byte instruction: the $00 opcode plus a "signature" byte
    // (officially unused, sometimes used for software vectoring). The CPU
    // already incremented PC once after fetching the opcode, so PC now
    // points at the signature byte. The return address pushed to the stack
    // must skip *past* the signature byte, hence the extra ++ here.
    // Missing this offset makes RTI from a BRK handler return to the
    // signature byte (which the CPU then tries to execute as an opcode).
    programCounter++;
    pushProgramCounter();
    memory->memWrite((uint16_t)(0x100 + stackPointer), statusRegister | M6502::Status::B | 0x20);
    stackPointer--;
    cycles++;                       // P at 4, the vector at 5-6
    statusRegister |= M6502::Status::I;
    if (cpuMode == CpuMode::CMOS) statusRegister &= ~M6502::Status::D;
    memory->noteInterruptEntry();
    // BRK = 7 cycles on both NMOS and CMOS: [B] MCS6500 Hardware Manual
    // A.5.4; Sather IIe Tables 4.1, 4.3. fetch(1)+Imp(1)+pushPC(2)+P(1)+vector(2) = 7.
    programCounter = sequenceVector(Sequence::Brk);
}

void M6502::RTI(void)
{
    // [B] MCS6500 Hardware Manual A.5.5, [A] 6502Decoder: fetch + Imp + pull P + PC = 6 cycles.
    pullProcessorStatus(); // RTI pulls P two cycles before the final PC byte.
    popProgramCounter();
    memory->noteInterruptReturn();
}

void M6502::JMP(void)
{
    programCounter = op;
}

void M6502::RTS(void)
{
    // [B] MOS MCS6500 Hardware Manual, appendix A.5.7, T2 and T5.
    discard(static_cast<uint16_t>(0x100 + stackPointer));
    cycles++;
    popProgramCounter();
    discard(programCounter);
    programCounter++;
    cycles++;                       // PC increment at 5: 6 total
}

void M6502::JSR(void)
{
    // [B] MOS Hardware Manual, appendix A.5.3: read the old stack slot
    // between fetching the low target byte and pushing the return address.
    // [A] 6502Decoder, beeb/reset.bin.gz: six-cycle JSRs show R,R,R,W,W,R.
    uint8_t lo = memory->memRead(programCounter++);
    ++cycles;
    discard(static_cast<uint16_t>(0x100 + stackPointer));
    ++cycles;
    pushProgramCounter();
    if (debugHook_) debugHook_->onJsrPush();
    programCounter = lo + (memory->memRead(programCounter) << 8);
    cycles++;
}

void M6502::branch(void)
{
    // [B] MCS6500 Programming Manual, examples 5.8–5.9: read the fall-through PC.
    // Page correction adds a read with the old high byte and target low byte (65C02: the same PC).
    discard(programCounter);
    cycles++;
    if ((programCounter & 0xFF00) != (op & 0xFF00)) {
        discard(cpuMode == CpuMode::NMOS
                    ? static_cast<uint16_t>((programCounter & 0xFF00) | (op & 0x00FF)) : programCounter);
        cycles++;
    }
    programCounter = op;
}

void M6502::BNE(void)
{
    if (!(statusRegister & M6502::Status::Z))
        branch();
}

void M6502::BEQ(void)
{
    if (statusRegister & M6502::Status::Z)
        branch();
}

void M6502::BVC(void)
{
    if (!(statusRegister & M6502::Status::V))
        branch();
}

void M6502::BVS(void)
{
    if (statusRegister & M6502::Status::V)
        branch();
}

void M6502::BCC(void)
{
    if (!(statusRegister & M6502::Status::C))
        branch();
}

void M6502::BCS(void)
{
    if (statusRegister & M6502::Status::C)
        branch();
}

void M6502::BPL(void)
{
    if (!(statusRegister & M6502::Status::N))
        branch();
}

void M6502::BMI(void)
{
    if (statusRegister & M6502::Status::N)
        branch();
}

void M6502::TAX(void)
{
    xRegister = accumulator;
    setStatusRegisterNZ(accumulator);
}

void M6502::TXA(void)
{
    accumulator = xRegister;
    setStatusRegisterNZ(accumulator);
}

void M6502::TAY(void)
{
    yRegister = accumulator;
    setStatusRegisterNZ(accumulator);
}

void M6502::TYA(void)
{
    accumulator = yRegister;
    setStatusRegisterNZ(accumulator);
}

void M6502::TXS(void)
{
    stackPointer = xRegister;
}

void M6502::TSX(void)
{
    xRegister = stackPointer;
    setStatusRegisterNZ(xRegister);
}

void M6502::CLC(void)
{
    statusRegister &= ~M6502::Status::C;
}

void M6502::SEC(void)
{
    statusRegister |= M6502::Status::C;
}

void M6502::CLI(void)
{
    if (statusRegister & Status::I) irqPoll_ = IrqPoll::Masked;
    statusRegister &= ~M6502::Status::I;
}

void M6502::SEI(void)
{
    if (!(statusRegister & Status::I) && getIrqSourceMask()) irqPoll_ = IrqPoll::Accepted;
    Imp(); // SEI samples after the opcode fetch, before this discarded read.
    statusRegister |= M6502::Status::I;
}

void M6502::CLV(void)
{
    statusRegister &= ~M6502::Status::V;
}

void M6502::CLD(void)
{
    statusRegister &= ~M6502::Status::D;
}

void M6502::SED(void)
{
    statusRegister |= M6502::Status::D;
}

void M6502::NOP(void)
{
}

// ─── 65C02 additions ──────────────────────────────────────────────────────

void M6502::BRA(void)
{
    branch();   // always taken: [B] Sather IIe Table 4.4 p. 4-28 (page image), rows 9-10, as BEQ
}

void M6502::STZ(void)
{
    memory->memWrite(op, 0);
    cycles++;
}

// 65C02 INC A / DEC A ($1A/$3A) are 2-cycle implied-accumulator ops:
// the fetch (executeOpcode seeds cycles=1) plus the implied cycle added
// by the Imp addressing handler. Like INX/DEX/INY/DEY, the operation
// body adds NOTHING further. (Previously these added +2, charging 4.)
void M6502::INA(void)
{
    accumulator++;
    setStatusRegisterNZ(accumulator);
}

void M6502::DEA(void)
{
    accumulator--;
    setStatusRegisterNZ(accumulator);
}

void M6502::PHX(void)
{
    memory->memWrite(static_cast<uint16_t>(0x100 + stackPointer), xRegister);
    stackPointer--;
    cycles++;
}

void M6502::PHY(void)
{
    memory->memWrite(static_cast<uint16_t>(0x100 + stackPointer), yRegister);
    stackPointer--;
    cycles++;
}

void M6502::PLX(void)
{
    discard(static_cast<uint16_t>(0x100 + stackPointer));
    stackPointer++;
    cycles++;                       // the pull is cycle 3, as PLA
    xRegister = memory->memRead(static_cast<uint16_t>(stackPointer + 0x100));
    setStatusRegisterNZ(xRegister);
    cycles++;
}

void M6502::PLY(void)
{
    discard(static_cast<uint16_t>(0x100 + stackPointer));
    stackPointer++;
    cycles++;                       // the pull is cycle 3, as PLA
    yRegister = memory->memRead(static_cast<uint16_t>(stackPointer + 0x100));
    setStatusRegisterNZ(yRegister);
    cycles++;
}

void M6502::BIT_imm(void)
{
    // [B] Eyes & Lichty, Programming the 65816, instruction tables note 17.
    // BIT #imm (65C02 only). Unlike BIT zp/abs, the immediate variant only
    // affects Z — V and N stay put. (Imm() set op to the PC of the
    // immediate byte, so memRead(op) reads the value.) MAME
    // `ow65c02.lst:228-235` @ mame0289 (bit_imm) charges 2 cycles; we add 1 here to bring
    // fetch(1)+Imm(0)+BIT_imm(1) to MAME's 2.
    const uint8_t val = memory->memRead(op);
    if (!(val & accumulator)) statusRegister |= M6502::Status::Z;
    else                      statusRegister &= ~M6502::Status::Z;
    cycles += 1;
}

void M6502::TSB(void)
{
    // Test and Set Bits: Z = (mem AND A == 0); mem = mem | A.
    const uint8_t orig = memory->memRead(op);
    cycles++;                       // the second bus cycle lands on k+1
    rmwSecondBusCycle(op, orig);
    cycles++;                       // ...and the write on k+2
    if (!(orig & accumulator)) statusRegister |= M6502::Status::Z;
    else                       statusRegister &= ~M6502::Status::Z;
    memory->memWrite(op, static_cast<uint8_t>(orig | accumulator));
    cycles += 1;     // RMW: read + 2 internal + write
}

void M6502::TRB(void)
{
    // Test and Reset Bits: Z = (mem AND A == 0); mem = mem & ~A.
    const uint8_t orig = memory->memRead(op);
    cycles++;                       // the second bus cycle lands on k+1
    rmwSecondBusCycle(op, orig);
    cycles++;                       // ...and the write on k+2
    if (!(orig & accumulator)) statusRegister |= M6502::Status::Z;
    else                       statusRegister &= ~M6502::Status::Z;
    memory->memWrite(op, static_cast<uint8_t>(orig & ~accumulator));
    cycles += 1;
}

// ── Rockwell SMBn / RMBn / BBRn / BBSn ────────────────────────────────
// Templated on the bit index N (0..7). Each generates a distinct
// member-function instantiation that the dispatch table can target.

// [A] hoglet67/6502Decoder, dormann_d65c11 capture of a Rockwell R65C02: RMB/SMB 5 cycles, one
// write, in the last; BBR/BBS 5, 6 when taken. [B] 7 on a page cross: Sather, Understanding the
// Apple IIe, Table 4.3 row 35 p. 4-27 (page image). Each bus access is issued while `cycles` equals its bus cycle
// (the opcode fetch is cycle 0), in
// MAME's order: zp operand, zp read, a second (dummy) zp read, then the
// write — or, for BBR/BBS, the branch offset AFTER the two zp reads.

template <int N>
void M6502::SMBn(void)
{
    const uint8_t zp = memory->memRead(programCounter++);   // cycle 1
    cycles++;
    uint8_t v = memory->memRead(zp);                         // cycle 2
    cycles++;
    (void)memory->memRead(zp);                               // cycle 3
    cycles++;
    v |= static_cast<uint8_t>(1u << N);
    memory->memWrite(zp, v);                                 // cycle 4
    cycles++;
}

template <int N>
void M6502::RMBn(void)
{
    const uint8_t zp = memory->memRead(programCounter++);
    cycles++;
    uint8_t v = memory->memRead(zp);
    cycles++;
    (void)memory->memRead(zp);
    cycles++;
    v &= static_cast<uint8_t>(~(1u << N));
    memory->memWrite(zp, v);
    cycles++;
}

template <int N>
void M6502::BBRn(void)
{
    const uint8_t zp = memory->memRead(programCounter++);   // cycle 1
    cycles++;
    const uint8_t v = memory->memRead(zp);                   // cycle 2
    cycles++;
    (void)memory->memRead(zp);                               // cycle 3
    cycles++;
    const int8_t offset = static_cast<int8_t>(memory->memRead(programCounter++));
    cycles++;                                                // cycle 4
    if ((v & (1u << N)) == 0) {
        op = static_cast<uint16_t>(programCounter + offset);
        branch();   // its dropped reads too ([B] Sather IIe Table 4.3 rows 34-35, page image)
    }
}

template <int N>
void M6502::BBSn(void)
{
    const uint8_t zp = memory->memRead(programCounter++);
    cycles++;
    const uint8_t v = memory->memRead(zp);
    cycles++;
    (void)memory->memRead(zp);
    cycles++;
    const int8_t offset = static_cast<int8_t>(memory->memRead(programCounter++));
    cycles++;
    if ((v & (1u << N)) != 0) {
        op = static_cast<uint16_t>(programCounter + offset);
        branch();   // its dropped reads too ([B] Sather IIe Table 4.3 rows 34-35, page image)
    }
}

// Explicit instantiations so the function pointers in opcodeTable resolve.
template void M6502::SMBn<0>(); template void M6502::SMBn<1>();
template void M6502::SMBn<2>(); template void M6502::SMBn<3>();
template void M6502::SMBn<4>(); template void M6502::SMBn<5>();
template void M6502::SMBn<6>(); template void M6502::SMBn<7>();
template void M6502::RMBn<0>(); template void M6502::RMBn<1>();
template void M6502::RMBn<2>(); template void M6502::RMBn<3>();
template void M6502::RMBn<4>(); template void M6502::RMBn<5>();
template void M6502::RMBn<6>(); template void M6502::RMBn<7>();
template void M6502::BBRn<0>(); template void M6502::BBRn<1>();
template void M6502::BBRn<2>(); template void M6502::BBRn<3>();
template void M6502::BBRn<4>(); template void M6502::BBRn<5>();
template void M6502::BBRn<6>(); template void M6502::BBRn<7>();
template void M6502::BBSn<0>(); template void M6502::BBSn<1>();
template void M6502::BBSn<2>(); template void M6502::BBSn<3>();
template void M6502::BBSn<4>(); template void M6502::BBSn<5>();
template void M6502::BBSn<6>(); template void M6502::BBSn<7>();

// WDC WAI / STP. Both park on the `halted` latch step() already tests, so
// neither costs the hot path a branch (docs/PERFORMANCE.md §§ 8.2/8.5):
// STP until a reset, WAI until an interrupt line (MEMORY-004).
void M6502::WAI(void)
{
    // WDC `WAI` suspends the CPU until an IRQ or NMI is asserted, and wakes
    // even when I=1: then execution goes on at PC+1 WITHOUT the vector.
    // [B] WDC W65C816S data sheet (2024-03-13) § 7.13 p. 52, the sibling
    // part's WAI: with I set the IRQ "will cause the next instruction
    // (following the WAI instruction) to be executed without going to the
    // IRQB interrupt handler". [D] MAME `ow65c02.lst:875-881` @ mame0289: same.
    // PC already points past WAI; step()'s halted branch lifts the latch on
    // NMI or an IRQ source and falls into the normal interrupt poll.
    // [A] gfoot, 6502Decoder issue #10 (2023-08-30), logic-analyser captures of a
    // 65C02 with WAI: with /IRQ already low "WAI finishes in three cycles"; a
    // masked IRQ and an NMI both end it. The fetch already seeded 1.
    halted   = true;
    waiting_ = true;
    cycles += 2;
}

void M6502::STP(void)
{
    // WDC `STP` ($DB) halts the CPU until a RESET. [A] gfoot, 6502Decoder issue
    // #10 (2023-08-30), logic-analyser captures: it "just stops ... until the
    // next reset". [D] MAME `ow65c02.lst:784-787` @ mame0289 (stp_imp): only
    // the RESET line breaks out. NMI does **not** wake STP (unlike WAI).
    //
    // POM2 can't run a forever loop inside one instruction (we're
    // cooperative-stepping), so we set a sticky `halted` flag.
    // `step()` short-circuits to a cycle-consuming no-op while the
    // flag is set, and `softReset()` / `hardReset()` clear it.
    halted = true;
    // 3 cycles for STP itself: [B] W65C816S sheet (2024) p. 40 (text), the sibling; MAME has none;
    // the halt then eats cycles via the `halted` short-circuit in step().
    cycles += 2;
}

void M6502::setCpuMode(CpuMode mode)
{
    ownCpuMode = mode;
    applyDispatch(substituted() ? CpuMode::CMOS : mode);
}

void M6502::setSubstituteSource(bool& source, bool on)   // either source (M6502.h)
{
    if (on == source) return;
    source = on;
    applyDispatch(substituted() ? CpuMode::CMOS : ownCpuMode);
}

void M6502::applyDispatch(CpuMode mode)
{
    cpuMode = mode;
    std::memcpy(opcodeTable, kCmosTable, sizeof(opcodeTable));
    if (mode == CpuMode::CMOS) {
        // instructionSet()'s rule: WAI/STP on the superset only, the bit ops on it
        // and on a TransWarp's Rockwell part. 1-byte, 1-cycle NOPs elsewhere.
        const auto nop = OpcodeEntry{&M6502::Unoff, nullptr};
        const auto isa = instructionSet();
        for (int hi = 0; isa == pom2::Cpu6502Set::Ncr65C02 && hi < 16; ++hi) {
            opcodeTable[(hi << 4) | 0x07] = opcodeTable[(hi << 4) | 0x0F] = nop;
        }
        if (isa != pom2::Cpu6502Set::Superset65C02) {
            opcodeTable[0xCB] = nop;
            opcodeTable[0xDB] = nop;
        }
        return;
    }

    // NMOS 6502: replace every 65C02-only addition with a placeholder
    // matching the original NMOS behaviour (NOP of correct byte length,
    // or KIL/Hang for the (zp)-mode opcodes that NMOS halts on).
    auto u1 = OpcodeEntry{&M6502::Unoff1, nullptr};   // 1-byte, 2 cyc (NMOS)
    auto u2 = OpcodeEntry{&M6502::Unoff2, nullptr};
    auto u3 = OpcodeEntry{&M6502::Unoff3, nullptr};
    auto kil = OpcodeEntry{&M6502::Hang,  nullptr};

    // 1-byte additions.
    opcodeTable[0x1A] = u1; // INA
    opcodeTable[0x3A] = u1; // DEA
    opcodeTable[0x5A] = u1; // PHY
    opcodeTable[0x7A] = u1; // PLY
    opcodeTable[0xDA] = u1; // PHX
    opcodeTable[0xFA] = u1; // PLX

    // 2-byte additions. On NMOS these decode as undocumented NOPs whose
    // TIMING follows the mode ([D] MAME om6502.lst:2251-2267 @ mame0289) — the generic
    // 3-cycle Unoff2 is only right for the zp forms. zp,X costs 4 (same
    // class as $54/$D4/$F4 = UnoffZpX) and #imm costs 2 (same class as
    // $82/$C2/$E2 = UnoffImm); the old flat mapping drifted 1 cycle per
    // instruction in cycle-counted loops (the Mr. Robot RWTS drift class).
    opcodeTable[0x04] = u2;                                     // NOP zp (3)
    opcodeTable[0x14] = OpcodeEntry{&M6502::UnoffZpX, nullptr}; // NOP zp,X (4)
    opcodeTable[0x34] = OpcodeEntry{&M6502::UnoffZpX, nullptr}; // NOP zp,X (4)
    opcodeTable[0x64] = u2;                                     // NOP zp (3)
    opcodeTable[0x74] = OpcodeEntry{&M6502::UnoffZpX, nullptr}; // NOP zp,X (4)
    opcodeTable[0x80] = OpcodeEntry{&M6502::UnoffImm, nullptr}; // NOP #imm (2)
    opcodeTable[0x89] = OpcodeEntry{&M6502::UnoffImm, nullptr}; // NOP #imm (2)

    // (zp)-indirect mode opcodes — NMOS treats these as KIL (halt).
    opcodeTable[0x12] = kil; // ORA (zp)
    opcodeTable[0x32] = kil; // AND (zp)
    opcodeTable[0x52] = kil; // EOR (zp)
    opcodeTable[0x72] = kil; // ADC (zp)
    opcodeTable[0x92] = kil; // STA (zp)
    opcodeTable[0xB2] = kil; // LDA (zp) — the canonical NMOS halt
    opcodeTable[0xD2] = kil; // CMP (zp)
    opcodeTable[0xF2] = kil; // SBC (zp)

    // Reserved $x2 column on NMOS = also KIL (halt). The CMOS table
    // remapped these to 2-byte NOP (the 65C02 reserved them as future expansion; [A]
    // hoglet67/6502Decoder, dormann_d65c11 capture of a Rockwell R65C02: $02, $22 and $42 take 2
    // cycles and read 2 bytes). For NMOS we restore the documented halt semantics.
    // Klaus's 6502 functional test doesn't exercise these (skip_nop
    // skips them when the CPU == 6502), but tightly-cracked NMOS-only
    // software occasionally embeds $02/$22/$42/$62 to trip 65C02-port
    // pirates — keep the halt path faithful.
    opcodeTable[0x02] = kil;
    opcodeTable[0x22] = kil;
    opcodeTable[0x42] = kil;
    opcodeTable[0x62] = kil;

    // 3-byte additions. Same rule: NMOS NOP abs ($0C) and NOP abs,X
    // ($1C/$3C/$7C) cost 4 cycles ([D] MAME om6502.lst:2232-2249 @ mame0289; abs,X
    // is 4+p: UnoffAbsX charges the page cross). SHY/SHX ($9C/$9E) are 5;
    // installNmosUndocumented() replaces these u3 entries below.
    opcodeTable[0x0C] = OpcodeEntry{&M6502::UnoffAbs4, nullptr}; // NOP abs (4)
    opcodeTable[0x1C] = OpcodeEntry{&M6502::UnoffAbsX, nullptr}; // NOP abs,X (4+p)
    opcodeTable[0x3C] = OpcodeEntry{&M6502::UnoffAbsX, nullptr}; // NOP abs,X (4+p)
    opcodeTable[0x7C] = OpcodeEntry{&M6502::UnoffAbsX, nullptr}; // NOP abs,X (4+p)
    opcodeTable[0x9C] = u3; // SHY abs,X (5)
    opcodeTable[0x9E] = u3; // SHX abs,Y (5)
    // $5C: the 65C02 8-cycle oddball is CMOS-only; on NMOS it is a plain
    // undocumented NOP abs,X (3 bytes, 4 cycles — MAME om6502.lst).
    opcodeTable[0x5C] = OpcodeEntry{&M6502::UnoffAbsX, nullptr};
    // $DC/$FC are indexed only on NMOS. The CMOS forms read the
    // unindexed address in four cycles (UnoffAbs4).
    opcodeTable[0xDC] = OpcodeEntry{&M6502::UnoffAbsX, nullptr};
    opcodeTable[0xFC] = OpcodeEntry{&M6502::UnoffAbsX, nullptr};

    // Rockwell SMBn / RMBn (2-byte) and BBRn / BBSn (3-byte).
    for (int n = 0; n < 8; ++n) {
        opcodeTable[0x07 + n * 0x10] = u2; // RMBn zp ($07..$77)
        opcodeTable[0x87 + n * 0x10] = u2; // SMBn zp ($87..$F7)
        opcodeTable[0x0F + n * 0x10] = u3; // BBRn zp,offset
        opcodeTable[0x8F + n * 0x10] = u3; // BBSn zp,offset
    }
    // NMOS undocumented multi-byte opcodes WITH their results (SLO/RLA/SRE/
    // RRA/SAX/LAX/DCP/ISC, ANC/ALR/ARR/ANE/LXA/SBX/USBC, SHA/SHX/SHY/TAS/
    // LAS): M6502_Undoc.cpp. They were length- and cycle-correct NOPs, and
    // the French Touch corpus machine's cycle-counted code uses LAX/SAX/SLO.
    installNmosUndocumented();
}

void M6502::Hang(void)
{
    // NMOS KIL/JAM: the sequencer stops dead — the address bus freezes
    // and NOTHING but RESET recovers, not even NMI. Re-pointing PC at
    // the opcode (the old model) left the CPU executing a 2-cycle loop
    // that step() still interrupted, so an IRQ-driven program could walk
    // out of a jam that real silicon never releases. Route through the
    // same `halted` latch STP uses: step() short-circuits BEFORE the
    // IRQ/NMI poll, and soft/hardReset clear it (the latch is also
    // snapshotted, so a rewind out of a jam works).
    programCounter--;
    cycles += 2;
    halted = true;
}

// Master 65C02 dispatch table: each entry is {addressingMode, operation}.
// For single-function opcodes (JSR, Hang, Unoff*), operation is nullptr.
// The instance `opcodeTable` is rebuilt from this by applyDispatch —
// setCpuMode, setNcr65C02, setCmosSubstitute, setSocketCmos — which then removes the
// 65C02 additions (NMOS) or the Rockwell/WDC ones (NCR).
const M6502::OpcodeEntry M6502::kCmosTable[256] = {
    /* 0x00 */ {&M6502::Imp,      &M6502::BRK},
    /* 0x01 */ {&M6502::IndZeroX,  &M6502::ORA},
    /* 0x02 */ {&M6502::UnoffImm,  nullptr},          // 65C02: NOP imm (2 bytes, 2 cyc)
                                                       // NMOS:  KIL — overridden in setCpuMode(NMOS)
    /* 0x03 */ {&M6502::Unoff,     nullptr},
    /* 0x04 */ {&M6502::Zero,      &M6502::TSB},     // 65C02 TSB zp
    /* 0x05 */ {&M6502::Zero,      &M6502::ORA},
    /* 0x06 */ {&M6502::Zero,      &M6502::ASL},
    /* 0x07 */ {&M6502::RMBn<0>,   nullptr},
    /* 0x08 */ {&M6502::Imp,       &M6502::PHP},
    /* 0x09 */ {&M6502::Imm,       &M6502::ORA},
    /* 0x0A */ {&M6502::Imp,       &M6502::ASL_A},
    /* 0x0B */ {&M6502::Unoff,     nullptr},          // 65C02: NOP 1B; NMOS: undoc ANC #imm
    /* 0x0C */ {&M6502::Abs,       &M6502::TSB},     // 65C02 TSB abs
    /* 0x0D */ {&M6502::Abs,       &M6502::ORA},
    /* 0x0E */ {&M6502::Abs,       &M6502::ASL},
    /* 0x0F */ {&M6502::BBRn<0>,   nullptr},

    /* 0x10 */ {&M6502::Rel,       &M6502::BPL},
    /* 0x11 */ {&M6502::IndZeroY,  &M6502::ORA},
    /* 0x12 */ {&M6502::IndZero,   &M6502::ORA},     // 65C02 ORA (zp)
    /* 0x13 */ {&M6502::Unoff,     nullptr},
    /* 0x14 */ {&M6502::Zero,      &M6502::TRB},     // 65C02 TRB zp
    /* 0x15 */ {&M6502::ZeroX,     &M6502::ORA},
    /* 0x16 */ {&M6502::ZeroX,     &M6502::ASL},
    /* 0x17 */ {&M6502::RMBn<1>,   nullptr},
    /* 0x18 */ {&M6502::Imp,       &M6502::CLC},
    /* 0x19 */ {&M6502::AbsY,      &M6502::ORA},
    /* 0x1A */ {&M6502::Imp,       &M6502::INA},     // 65C02 INA
    /* 0x1B */ {&M6502::Unoff,     nullptr},
    /* 0x1C */ {&M6502::Abs,       &M6502::TRB},     // 65C02 TRB abs
    /* 0x1D */ {&M6502::AbsX,      &M6502::ORA},
    /* 0x1E */ {&M6502::RmwAbsX,   &M6502::ASL},
    /* 0x1F */ {&M6502::BBRn<1>,   nullptr},

    /* 0x20 */ {&M6502::JSR,       nullptr},
    /* 0x21 */ {&M6502::IndZeroX,  &M6502::AND},
    /* 0x22 */ {&M6502::UnoffImm,  nullptr},          // 65C02: NOP imm; NMOS: KIL
    /* 0x23 */ {&M6502::Unoff,     nullptr},
    /* 0x24 */ {&M6502::Zero,      &M6502::BIT},
    /* 0x25 */ {&M6502::Zero,      &M6502::AND},
    /* 0x26 */ {&M6502::Zero,      &M6502::ROL},
    /* 0x27 */ {&M6502::RMBn<2>,   nullptr},
    /* 0x28 */ {&M6502::Imp,       &M6502::PLP},
    /* 0x29 */ {&M6502::Imm,       &M6502::AND},
    /* 0x2A */ {&M6502::Imp,       &M6502::ROL_A},
    /* 0x2B */ {&M6502::Unoff,     nullptr},          // 65C02: NOP 1B; NMOS: undoc ANC #imm
    /* 0x2C */ {&M6502::Abs,       &M6502::BIT},
    /* 0x2D */ {&M6502::Abs,       &M6502::AND},
    /* 0x2E */ {&M6502::Abs,       &M6502::ROL},
    /* 0x2F */ {&M6502::BBRn<2>,   nullptr},

    /* 0x30 */ {&M6502::Rel,       &M6502::BMI},
    /* 0x31 */ {&M6502::IndZeroY,  &M6502::AND},
    /* 0x32 */ {&M6502::IndZero,   &M6502::AND},     // 65C02 AND (zp)
    /* 0x33 */ {&M6502::Unoff,     nullptr},
    /* 0x34 */ {&M6502::ZeroX,     &M6502::BIT},     // 65C02 BIT zp,X
    /* 0x35 */ {&M6502::ZeroX,     &M6502::AND},
    /* 0x36 */ {&M6502::ZeroX,     &M6502::ROL},
    /* 0x37 */ {&M6502::RMBn<3>,   nullptr},
    /* 0x38 */ {&M6502::Imp,       &M6502::SEC},
    /* 0x39 */ {&M6502::AbsY,      &M6502::AND},
    /* 0x3A */ {&M6502::Imp,       &M6502::DEA},     // 65C02 DEA
    /* 0x3B */ {&M6502::Unoff,     nullptr},
    /* 0x3C */ {&M6502::AbsX,      &M6502::BIT},     // 65C02 BIT abs,X
    /* 0x3D */ {&M6502::AbsX,      &M6502::AND},
    /* 0x3E */ {&M6502::RmwAbsX,   &M6502::ROL},
    /* 0x3F */ {&M6502::BBRn<3>,   nullptr},

    /* 0x40 */ {&M6502::Imp,       &M6502::RTI},
    /* 0x41 */ {&M6502::IndZeroX,  &M6502::EOR},
    /* 0x42 */ {&M6502::UnoffImm,  nullptr},          // 65C02: NOP imm; NMOS: KIL
    /* 0x43 */ {&M6502::Unoff,     nullptr},
    /* 0x44 */ {&M6502::Unoff2,    nullptr},
    /* 0x45 */ {&M6502::Zero,      &M6502::EOR},
    /* 0x46 */ {&M6502::Zero,      &M6502::LSR},
    /* 0x47 */ {&M6502::RMBn<4>,   nullptr},
    /* 0x48 */ {&M6502::Imp,       &M6502::PHA},
    /* 0x49 */ {&M6502::Imm,       &M6502::EOR},
    /* 0x4A */ {&M6502::Imp,       &M6502::LSR_A},
    /* 0x4B */ {&M6502::Unoff,     nullptr},
    /* 0x4C */ {&M6502::Abs,       &M6502::JMP},
    /* 0x4D */ {&M6502::Abs,       &M6502::EOR},
    /* 0x4E */ {&M6502::Abs,       &M6502::LSR},
    /* 0x4F */ {&M6502::BBRn<4>,   nullptr},

    /* 0x50 */ {&M6502::Rel,       &M6502::BVC},
    /* 0x51 */ {&M6502::IndZeroY,  &M6502::EOR},
    /* 0x52 */ {&M6502::IndZero,   &M6502::EOR},     // 65C02 EOR (zp)
    /* 0x53 */ {&M6502::Unoff,     nullptr},
    /* 0x54 */ {&M6502::UnoffZpX,  nullptr},          // NOP zp,X (2 bytes, 4 cyc)
    /* 0x55 */ {&M6502::ZeroX,     &M6502::EOR},
    /* 0x56 */ {&M6502::ZeroX,     &M6502::LSR},
    /* 0x57 */ {&M6502::RMBn<5>,   nullptr},
    /* 0x58 */ {&M6502::Imp,       &M6502::CLI},
    /* 0x59 */ {&M6502::AbsY,      &M6502::EOR},
    /* 0x5A */ {&M6502::Imp,       &M6502::PHY},     // 65C02 PHY
    /* 0x5B */ {&M6502::Unoff,     nullptr},
    /* 0x5C */ {&M6502::Unoff5C,   nullptr},          // 65C02 oddball: 3 bytes, 8 cyc
    /* 0x5D */ {&M6502::AbsX,      &M6502::EOR},
    /* 0x5E */ {&M6502::RmwAbsX,   &M6502::LSR},
    /* 0x5F */ {&M6502::BBRn<5>,   nullptr},

    /* 0x60 */ {&M6502::Imp,       &M6502::RTS},
    /* 0x61 */ {&M6502::IndZeroX,  &M6502::ADC},
    /* 0x62 */ {&M6502::UnoffImm,  nullptr},          // 65C02: NOP imm; NMOS: KIL
    /* 0x63 */ {&M6502::Unoff,     nullptr},
    /* 0x64 */ {&M6502::Zero,      &M6502::STZ},     // 65C02 STZ zp
    /* 0x65 */ {&M6502::Zero,      &M6502::ADC},
    /* 0x66 */ {&M6502::Zero,      &M6502::ROR},
    /* 0x67 */ {&M6502::RMBn<6>,   nullptr},
    /* 0x68 */ {&M6502::Imp,       &M6502::PLA},
    /* 0x69 */ {&M6502::Imm,       &M6502::ADC},
    /* 0x6A */ {&M6502::Imp,       &M6502::ROR_A},
    /* 0x6B */ {&M6502::Unoff,     nullptr},
    /* 0x6C */ {&M6502::Ind,       &M6502::JMP},
    /* 0x6D */ {&M6502::Abs,       &M6502::ADC},
    /* 0x6E */ {&M6502::Abs,       &M6502::ROR},
    /* 0x6F */ {&M6502::BBRn<6>,   nullptr},

    /* 0x70 */ {&M6502::Rel,       &M6502::BVS},
    /* 0x71 */ {&M6502::IndZeroY,  &M6502::ADC},
    /* 0x72 */ {&M6502::IndZero,   &M6502::ADC},     // 65C02 ADC (zp)
    /* 0x73 */ {&M6502::Unoff,     nullptr},
    /* 0x74 */ {&M6502::ZeroX,     &M6502::STZ},     // 65C02 STZ zp,X
    /* 0x75 */ {&M6502::ZeroX,     &M6502::ADC},
    /* 0x76 */ {&M6502::ZeroX,     &M6502::ROR},
    /* 0x77 */ {&M6502::RMBn<7>,   nullptr},
    /* 0x78 */ {&M6502::SEI,       nullptr},
    /* 0x79 */ {&M6502::AbsY,      &M6502::ADC},
    /* 0x7A */ {&M6502::Imp,       &M6502::PLY},     // 65C02 PLY
    /* 0x7B */ {&M6502::Unoff,     nullptr},
    /* 0x7C */ {&M6502::IndAbsX,   &M6502::JMP},     // 65C02 JMP (abs,X)
    /* 0x7D */ {&M6502::AbsX,      &M6502::ADC},
    /* 0x7E */ {&M6502::RmwAbsX,   &M6502::ROR},
    /* 0x7F */ {&M6502::BBRn<7>,   nullptr},

    /* 0x80 */ {&M6502::Rel,       &M6502::BRA},     // 65C02 BRA
    /* 0x81 */ {&M6502::IndZeroX,  &M6502::STA},
    /* 0x82 */ {&M6502::UnoffImm,  nullptr},          // 65C02: NOP imm; NMOS: DOP #imm
    /* 0x83 */ {&M6502::Unoff,     nullptr},
    /* 0x84 */ {&M6502::Zero,      &M6502::STY},
    /* 0x85 */ {&M6502::Zero,      &M6502::STA},
    /* 0x86 */ {&M6502::Zero,      &M6502::STX},
    /* 0x87 */ {&M6502::SMBn<0>,   nullptr},
    /* 0x88 */ {&M6502::Imp,       &M6502::DEY},
    /* 0x89 */ {&M6502::Imm,       &M6502::BIT_imm}, // 65C02 BIT #imm
    /* 0x8A */ {&M6502::Imp,       &M6502::TXA},
    /* 0x8B */ {&M6502::Unoff,     nullptr},
    /* 0x8C */ {&M6502::Abs,       &M6502::STY},
    /* 0x8D */ {&M6502::Abs,       &M6502::STA},
    /* 0x8E */ {&M6502::Abs,       &M6502::STX},
    /* 0x8F */ {&M6502::BBSn<0>,   nullptr},

    /* 0x90 */ {&M6502::Rel,       &M6502::BCC},
    /* 0x91 */ {&M6502::WIndZeroY, &M6502::STA},
    /* 0x92 */ {&M6502::IndZero,   &M6502::STA},     // 65C02 STA (zp)
    /* 0x93 */ {&M6502::Unoff,     nullptr},
    /* 0x94 */ {&M6502::ZeroX,     &M6502::STY},
    /* 0x95 */ {&M6502::ZeroX,     &M6502::STA},
    /* 0x96 */ {&M6502::ZeroY,     &M6502::STX},
    /* 0x97 */ {&M6502::SMBn<1>,   nullptr},
    /* 0x98 */ {&M6502::Imp,       &M6502::TYA},
    /* 0x99 */ {&M6502::WAbsY,     &M6502::STA},
    /* 0x9A */ {&M6502::Imp,       &M6502::TXS},
    /* 0x9B */ {&M6502::Unoff,     nullptr},
    /* 0x9C */ {&M6502::Abs,       &M6502::STZ},     // 65C02 STZ abs
    /* 0x9D */ {&M6502::WAbsX,     &M6502::STA},
    /* 0x9E */ {&M6502::WAbsX,     &M6502::STZ},     // 65C02 STZ abs,X
    /* 0x9F */ {&M6502::BBSn<1>,   nullptr},

    /* 0xA0 */ {&M6502::Imm,       &M6502::LDY},
    /* 0xA1 */ {&M6502::IndZeroX,  &M6502::LDA},
    /* 0xA2 */ {&M6502::Imm,       &M6502::LDX},
    /* 0xA3 */ {&M6502::Unoff,     nullptr},
    /* 0xA4 */ {&M6502::Zero,      &M6502::LDY},
    /* 0xA5 */ {&M6502::Zero,      &M6502::LDA},
    /* 0xA6 */ {&M6502::Zero,      &M6502::LDX},
    /* 0xA7 */ {&M6502::SMBn<2>,   nullptr},
    /* 0xA8 */ {&M6502::Imp,       &M6502::TAY},
    /* 0xA9 */ {&M6502::Imm,       &M6502::LDA},
    /* 0xAA */ {&M6502::Imp,       &M6502::TAX},
    /* 0xAB */ {&M6502::Unoff,     nullptr},
    /* 0xAC */ {&M6502::Abs,       &M6502::LDY},
    /* 0xAD */ {&M6502::Abs,       &M6502::LDA},
    /* 0xAE */ {&M6502::Abs,       &M6502::LDX},
    /* 0xAF */ {&M6502::BBSn<2>,   nullptr},

    /* 0xB0 */ {&M6502::Rel,       &M6502::BCS},
    /* 0xB1 */ {&M6502::IndZeroY,  &M6502::LDA},
    /* 0xB2 */ {&M6502::IndZero,   &M6502::LDA},     // 65C02 LDA (zp)
    /* 0xB3 */ {&M6502::Unoff,     nullptr},
    /* 0xB4 */ {&M6502::ZeroX,     &M6502::LDY},
    /* 0xB5 */ {&M6502::ZeroX,     &M6502::LDA},
    /* 0xB6 */ {&M6502::ZeroY,     &M6502::LDX},
    /* 0xB7 */ {&M6502::SMBn<3>,   nullptr},
    /* 0xB8 */ {&M6502::Imp,       &M6502::CLV},
    /* 0xB9 */ {&M6502::AbsY,      &M6502::LDA},
    /* 0xBA */ {&M6502::Imp,       &M6502::TSX},
    /* 0xBB */ {&M6502::Unoff,     nullptr},
    /* 0xBC */ {&M6502::AbsX,      &M6502::LDY},
    /* 0xBD */ {&M6502::AbsX,      &M6502::LDA},
    /* 0xBE */ {&M6502::AbsY,      &M6502::LDX},
    /* 0xBF */ {&M6502::BBSn<3>,   nullptr},

    /* 0xC0 */ {&M6502::Imm,       &M6502::CPY},
    /* 0xC1 */ {&M6502::IndZeroX,  &M6502::CMP},
    /* 0xC2 */ {&M6502::UnoffImm,  nullptr},          // 65C02: NOP imm; NMOS: DOP #imm
    /* 0xC3 */ {&M6502::Unoff,     nullptr},
    /* 0xC4 */ {&M6502::Zero,      &M6502::CPY},
    /* 0xC5 */ {&M6502::Zero,      &M6502::CMP},
    /* 0xC6 */ {&M6502::Zero,      &M6502::DEC},
    /* 0xC7 */ {&M6502::SMBn<4>,   nullptr},
    /* 0xC8 */ {&M6502::Imp,       &M6502::INY},
    /* 0xC9 */ {&M6502::Imm,       &M6502::CMP},
    /* 0xCA */ {&M6502::Imp,       &M6502::DEX},
    /* 0xCB */ {&M6502::WAI,       nullptr},
    /* 0xCC */ {&M6502::Abs,       &M6502::CPY},
    /* 0xCD */ {&M6502::Abs,       &M6502::CMP},
    /* 0xCE */ {&M6502::Abs,       &M6502::DEC},
    /* 0xCF */ {&M6502::BBSn<4>,   nullptr},

    /* 0xD0 */ {&M6502::Rel,       &M6502::BNE},
    /* 0xD1 */ {&M6502::IndZeroY,  &M6502::CMP},
    /* 0xD2 */ {&M6502::IndZero,   &M6502::CMP},     // 65C02 CMP (zp)
    /* 0xD3 */ {&M6502::Unoff,     nullptr},
    /* 0xD4 */ {&M6502::UnoffZpX,  nullptr},          // NOP zp,X (2 bytes, 4 cyc)
    /* 0xD5 */ {&M6502::ZeroX,     &M6502::CMP},
    /* 0xD6 */ {&M6502::ZeroX,     &M6502::DEC},
    /* 0xD7 */ {&M6502::SMBn<5>,   nullptr},
    /* 0xD8 */ {&M6502::Imp,       &M6502::CLD},
    /* 0xD9 */ {&M6502::AbsY,      &M6502::CMP},
    /* 0xDA */ {&M6502::Imp,       &M6502::PHX},     // 65C02 PHX
    /* 0xDB */ {&M6502::STP,       nullptr},
    /* 0xDC */ {&M6502::UnoffAbs4, nullptr},          // NOP abs (3 bytes, 4 cyc)
    /* 0xDD */ {&M6502::AbsX,      &M6502::CMP},
    /* 0xDE */ {&M6502::WAbsX,     &M6502::DEC},
    /* 0xDF */ {&M6502::BBSn<5>,   nullptr},

    /* 0xE0 */ {&M6502::Imm,       &M6502::CPX},
    /* 0xE1 */ {&M6502::IndZeroX,  &M6502::SBC},
    /* 0xE2 */ {&M6502::UnoffImm,  nullptr},          // 65C02: NOP imm; NMOS: DOP #imm
    /* 0xE3 */ {&M6502::Unoff,     nullptr},
    /* 0xE4 */ {&M6502::Zero,      &M6502::CPX},
    /* 0xE5 */ {&M6502::Zero,      &M6502::SBC},
    /* 0xE6 */ {&M6502::Zero,      &M6502::INC},
    /* 0xE7 */ {&M6502::SMBn<6>,   nullptr},
    /* 0xE8 */ {&M6502::Imp,       &M6502::INX},
    /* 0xE9 */ {&M6502::Imm,       &M6502::SBC},
    /* 0xEA */ {&M6502::Imp,       &M6502::NOP},
    /* 0xEB */ {&M6502::Unoff,     nullptr},          // 65C02: NOP 1B; NMOS: undoc SBC #imm
    /* 0xEC */ {&M6502::Abs,       &M6502::CPX},
    /* 0xED */ {&M6502::Abs,       &M6502::SBC},
    /* 0xEE */ {&M6502::Abs,       &M6502::INC},
    /* 0xEF */ {&M6502::BBSn<6>,   nullptr},

    /* 0xF0 */ {&M6502::Rel,       &M6502::BEQ},
    /* 0xF1 */ {&M6502::IndZeroY,  &M6502::SBC},
    /* 0xF2 */ {&M6502::IndZero,   &M6502::SBC},     // 65C02 SBC (zp)
    /* 0xF3 */ {&M6502::Unoff,     nullptr},
    /* 0xF4 */ {&M6502::UnoffZpX,  nullptr},          // NOP zp,X (2 bytes, 4 cyc)
    /* 0xF5 */ {&M6502::ZeroX,     &M6502::SBC},
    /* 0xF6 */ {&M6502::ZeroX,     &M6502::INC},
    /* 0xF7 */ {&M6502::SMBn<7>,   nullptr},
    /* 0xF8 */ {&M6502::Imp,       &M6502::SED},
    /* 0xF9 */ {&M6502::AbsY,      &M6502::SBC},
    /* 0xFA */ {&M6502::Imp,       &M6502::PLX},     // 65C02 PLX
    /* 0xFB */ {&M6502::Unoff,     nullptr},
    /* 0xFC */ {&M6502::UnoffAbs4, nullptr},          // NOP abs (3 bytes, 4 cyc)
    /* 0xFD */ {&M6502::AbsX,      &M6502::SBC},
    /* 0xFE */ {&M6502::WAbsX,     &M6502::INC},
    /* 0xFF */ {&M6502::BBSn<7>,   nullptr},
};

// Diagnostic — ring buffer of the last kPcTraceSize (256) non-sequential PC
// transitions (JMP/JSR/RTS/branch/interrupt). Sequential steps are not
// recorded; each slot holds {start of the instruction that left, where it
// went}, so the dump shows the 256 most recent control-flow transfers.
namespace {
constexpr int kPcTraceSize = 256;
using PcEdge = M6502::PcEdge;
// The ring is per CPU (M6502::pcTrace_): a card's own 65C02 shared it.
static_assert(kPcTraceSize == M6502::kPcTraceSize);

// Opt-in diagnostics, resolved once at load. They used to be function-local
// statics inside step()/executeOpcode(); a function-local static costs an
// initialisation-guard check (an acquire load + branch) on EVERY call, and
// these sit on the per-instruction path — measured at ~3 % of a banner
// profile for the three of them together. Namespace scope = plain loads.
const bool  g_crashTrap    = std::getenv("POM2_TRACE_HANG") != nullptr;
const bool  g_traceIllegal = std::getenv("POM2_TRACE_ILLEGAL") != nullptr;
FILE* const g_pcTrace_file = [] {
    const std::string p = pom2::envUtf8("POM2_TRACE_PC");
    return !p.empty() ? pom2::fopenUtf8(p, "w") : static_cast<FILE*>(nullptr);
}();
// Cap so a forgotten trace can't fill the disk. 3M instructions is ~130 MB
// and about 10 s of emulated time — raise it with POM2_TRACE_PC_MAX when
// the interesting window sits further in (a print after a boot + menu walk).
const long  g_pcTraceMax = [] {
    const char* m = std::getenv("POM2_TRACE_PC_MAX");
    const long v = m ? std::strtol(m, nullptr, 10) : 0;
    return v > 0 ? v : 3000000L;
}();
long        g_pcTraceN = 0;
// Both trace switches are fixed at startup. One gate covers both paths
// when neither diagnostic was requested.
const bool g_opcodeTrace = g_pcTrace_file || g_traceIllegal;
}
void M6502::executeOpcode(void)
{
    cycles = 0;   // the opcode fetch is bus cycle 0; counted right after it
    // Detect non-sequential PC transitions. "Sequential" = new PC is within a
    // few bytes of the previous instruction's start (covers 1..3 byte opcodes,
    // and a taken branch only when its offset is -2..+1). Anything else is a
    // control-flow event worth recording.
    if (prevValid_) {
        int delta = static_cast<int>(programCounter) - static_cast<int>(prevPc_);
        if (delta < 0 || delta > 3) {
            pcTrace_[pcTraceIdx_] = {prevPc_, programCounter};
            pcTraceIdx_ = (pcTraceIdx_ + 1) % kPcTraceSize;
        }
    }
    prevPc_ = programCounter;
    prevValid_ = true;

    // Trap any landing on the IIe Enhanced ROM reset entry ($FA62).
    // Triggered by hard/soft reset (PC fetched from $FFFC) *and* by any
    // JMP/JSR that targets $FA62 directly (e.g. games that exit via the
    // ROM cold-start path). Dumps the PC trace, the soft-reset magic
    // bytes ($03F2-$03F4), and the top of the stack so we can tell who
    // bounced us into the ROM.
    if (programCounter == 0xFA62 && diagnostics_ && iieRebootTraceEnabled()) {
        std::ostringstream oss;
        oss << std::hex << std::uppercase << std::setfill('0');
        oss << "IIe reset entry $FA62 hit"
            << " prevPC=$" << std::setw(4) << static_cast<int>(prevPc_)
            << " A=" << std::setw(2) << static_cast<int>(accumulator)
            << " X=" << std::setw(2) << static_cast<int>(xRegister)
            << " Y=" << std::setw(2) << static_cast<int>(yRegister)
            << " SP=" << std::setw(2) << static_cast<int>(stackPointer)
            << " $03F2=" << std::setw(2) << static_cast<int>(memory->memRead(0x03F2))
            << " $03F3=" << std::setw(2) << static_cast<int>(memory->memRead(0x03F3))
            << " $03F4=" << std::setw(2) << static_cast<int>(memory->memRead(0x03F4))
            << " stack(next 6):";
        for (int i = 1; i <= 6; ++i) {
            uint8_t sp = static_cast<uint8_t>(stackPointer + i);
            oss << " " << std::setw(2)
                << static_cast<int>(memory->memRead(0x100 + sp));
        }
        pom2::log().warn("CPU", oss.str());
        dumpPcTrace("IIe reset $FA62");
    }

    unsigned char opcode = memory->memRead(programCounter++);
    ++cycles;       // from 0, or from what an accelerator card charged the fetch (Memory::noteSlowBusCycle)

    const OpcodeEntry& entry = opcodeTable[opcode];
    if (g_opcodeTrace && diagnostics_) {
        // DIAGNOSTIC (POM2_TRACE_PC=path): log every instruction (PC, opcode,
        // A/X/Y) to a file for trace-diffing against a MAME reference. Capped.
        if (g_pcTrace_file) {
            FILE* const pcTrace  = g_pcTrace_file;
            long&       pcTraceN = g_pcTraceN;
            if (pcTraceN < g_pcTraceMax) {
                // cum = cumulative CPU cycles BEFORE this instruction (memory's
                // counter is bumped by advanceCycles after each opcode). Lets us
                // diff cycle accounting against a MAME totalcycles trace.
                const unsigned long long cum = memory
                    ? static_cast<unsigned long long>(memory->getCycleCounter())
                    : 0ULL;
                std::fprintf(pcTrace, "%04X %02X A=%02X X=%02X Y=%02X SP=%02X cyc=%llu\n",
                    static_cast<unsigned>(programCounter - 1), opcode,
                    accumulator, xRegister, yRegister, stackPointer, cum);
                if ((++pcTraceN % 4096) == 0) std::fflush(pcTrace);
            }
        }

        // DIAGNOSTIC (POM2_TRACE_ILLEGAL=1): log when execution hits an
        // unimplemented/undocumented opcode (Unoff* = NOP placeholder) or a
        // KIL (Hang). Used to find whether a crack's loader depends on an
        // illegal opcode POM2 doesn't model. Cheap when off.
        if (g_traceIllegal &&
            (entry.addrMode == &M6502::Unoff     ||
             entry.addrMode == &M6502::Unoff1    ||
             entry.addrMode == &M6502::Unoff2    ||
             entry.addrMode == &M6502::Unoff3    ||
             // Cycle/length-accurate placeholder variants: the undocumented
             // NOPs, $5C and $DC/$FC included. The undocumented opcodes with
             // results (M6502_Undoc.cpp) are modelled, and not logged.
             entry.addrMode == &M6502::UnoffImm  ||
             entry.addrMode == &M6502::UnoffZpX  ||
             entry.addrMode == &M6502::UnoffAbs4 ||
             entry.addrMode == &M6502::UnoffAbsX ||
             entry.addrMode == &M6502::Unoff5C   ||
             entry.addrMode == &M6502::Hang)) {
            char buf[64];
            std::snprintf(buf, sizeof(buf),
                "illegal/NOP opcode $%02X at $%04X", opcode,
                static_cast<int>(programCounter - 1));
            pom2::log().warn("CPU", buf);
        }
    }
    (this->*entry.addrMode)();
    if (entry.operation)
        (this->*entry.operation)();
}

void M6502::dumpPcTrace(const char* tag)
{
    std::ostringstream oss;
    oss << std::hex << std::uppercase << std::setfill('0') << tag << " (from->to):";
    for (int i = 0; i < kPcTraceSize; ++i) {
        int idx = (pcTraceIdx_ + i) % kPcTraceSize;
        const PcEdge& e = pcTrace_[idx];
        if (e.from == 0 && e.to == 0) continue;
        oss << " $" << std::setw(4) << static_cast<int>(e.from)
            << "->$" << std::setw(4) << static_cast<int>(e.to);
    }
    pom2::log().warn("CPU", oss.str());
}

void M6502::hardReset(void)
{
    nmiHold_ = false;
    sequence_ = Sequence::None;
    oneCycleNopEnd_ = kNoCycle;
    irqPoll_ = IrqPoll::Live;
    statusRegister = 0x24;
    statusRegister |= M6502::Status::I;
    stackPointer = 0xFF;
    accumulator = 0;
    xRegister = 0;
    yRegister = 0;
    halted = waiting_ = false;
    // RESET drops any pending NMI edge. It does NOT touch the IRQ source
    // mask: that mask is POM2's model of the wire-OR'd /IRQ line, an input
    // the devices drive, and RESET reaches the line only through the devices
    // that have a RESET pin. Every reset path runs their side first
    // (slotBus().reset() calls the onReset hooks, each of which releases its
    // contribution; resetSoftSwitches clears the VBL source), so the mask
    // already says what the devices say. Clearing it here as well modelled
    // nothing and DESYNCED the two (CPU-2, bug hunt 2026-11-01 round 2): a
    // chip with no RESET pin — the CCS 7710's 6850 — kept its interrupt
    // while the CPU forgot it, and since `assertIrq` is edge-tracked the card
    // could never raise the line again.
    // [B] MOS MCS6500 Hardware Manual (1976): /IRQ is a level input; RESET
    //     sets the I flag (done above), which is what masks it at start-up.
    NMI = 0;

    // Don't wipe the stack page on F12. Real 6502 reset only decrements
    // SP (the BRK-emulating reset sequence pushes PC/P without storing),
    // matching [D] MAME `apple2.cpp:325-331` @ mame0289 (machine_reset), which leaves RAM untouched. (This verb still loads SP = $FF, POM2's power-on register state; softReset() is the one that decrements.)
    // `EmulationController::coldBoot()` refills all RAM with the `00 FF` power-on pattern via
    // `Memory::clearRam()` when the user explicitly asks for a power-cycle.

    programCounter = memReadAbsolute(0xFFFC);
}

uint64_t M6502::getCycleCountNow() const
{
    if (!memory) return static_cast<uint64_t>(cycles);
    return memory->getCycleCounter() + static_cast<uint64_t>(cycles);
}

void M6502::softReset(void)
{
    nmiHold_ = false;
    sequence_ = Sequence::None;
    oneCycleNopEnd_ = kNoCycle;
    irqPoll_ = IrqPoll::Live;
    statusRegister |= M6502::Status::I;
    // 65C02 reset also clears D: [B] the NCR sheet quoted in handleIRQ, and W65C02S
    // data sheet § 3.11 p. 10. NMOS leaves D undefined; the safer
    // behaviour is to NOT touch D in NMOS mode.
    if (cpuMode == CpuMode::CMOS) {
        statusRegister &= ~M6502::Status::D;
    }
    halted = waiting_ = false;
    // Same interrupt-latch policy as hardReset: RESET drops a pending NMI
    // edge and leaves the IRQ line to the devices that drive it (CPU-2).
    NMI = 0;
    // The reset sequence is a faked BRK: SP falls by 3. [A] Sorbus "CPU Detection"
    // traces: a 6502 and a 65C02 READ $01xx three times, then $FFFC/D. [A] A 65SC02
    // (same page) and a BBC 65C12 (hoglet67/6502Decoder, master) WRITE PCH, PCL and
    // P there, as [B] GTE Microcircuits Data Book 1987 p. 1-11 says of the G65SCXXX.
    // [F] The //e's NCR part; POM2 writes nothing. Settled by: fill $0100-$01FF,
    // Ctrl-Reset, dump page 1 from the Monitor.
    stackPointer = static_cast<uint8_t>(stackPointer - 3);
    programCounter = memReadAbsolute(0xFFFC);
}

void M6502::setIrqLine(int sourceId, bool asserted)
{
    // Wire-OR semantics: every asserting source sets its own bit; the
    // CPU IRQ flag follows `irqSourceMask != 0`. Without this, two
    // cards plugged at once (e.g. Mockingboard + SSC) would race —
    // whichever one released last won, even if the other still wanted
    // the line asserted.
    const uint32_t bit = 1u << (sourceId & 31);
    // ONE atomic RMW and nothing else. A cross-thread caller (the SSC TCP
    // worker, the FujiNet relay) and the CPU thread cannot lose each other's
    // update this way. A derived `IRQ` flag stored right after the RMW used
    // to sit here, and that second store was the whole bug: thread A's
    // fetch_or could be followed by thread B's fetch_and + IRQ.store(0)
    // before A's own IRQ.store(1) — or, worse, B's deassert could win the
    // flag while its bit was still set in the mask, leaving mask != 0 with
    // the line down until some other card happened to touch it. `step()`
    // now reads the mask itself, so the level cannot disagree with it.
    if (asserted) irqSourceMask.fetch_or(bit,   std::memory_order_relaxed);
    else          irqSourceMask.fetch_and(~bit, std::memory_order_relaxed);
}

void M6502::setIRQ(int state)
{
    setIrqLine(IRQ_SRC_LEGACY, state != 0);
}

// The edge fell `cyclesAgo` cycles before the end of the cycles the cards are
// being given (0: in the last one). In an instruction's last cycle it is too
// late for that instruction: one more runs first. In a BRK or an IRQ's entry:
//   * NMOS, to its fourth cycle: the sequence takes the NMI's vector. The
//     handler finds the BRK's P, B set, and the BRK's own handler never runs;
//   * NMOS, later: after the first instruction of its handler;
//   * 65C02: the sequence ends as it began and the NMI's follows at once, as
//     after any instruction.
// [A] NMOS: blargg, cpu_interrupts_v2 tests 2 and 3 (nes-test-roms @ 97720008),
//     whose listed results are a real NES's: the 2A03 is the NMOS core. Five
//     clocks of NMI take the BRK. [D] nesdev "CPU interrupts" (2023-10-23),
//     from Visual 6502: which five.
// [A] 65C02: gfoot, 6502.org forum f=8 t=1797, 2023-12-06, bus logs of a WDC part
//     driven by an Arduino: "followed by an immediate NMI sequence"; a pulse
//     in the cycle before a SYNC is "too soon" for it. [B] W65C02S data sheet
//     Table 7-1 p. 30, and [B] NCR65C02, 1985 NCR data book p. 427: "BRK is
//     executed, then interrupt is executed". [F] The NCR part's bus cycles.
void M6502::setNMI(int cyclesAgo)
{
    if (NMI) return;
    NMI = 1;
    nmiHold_ = cyclesAgo <= 0;
    if (cpuMode != CpuMode::NMOS || sequence_ == Sequence::None || cycles != 7 ||
        memory->getCycleCounter() - sequenceAt_ != 7) return;
    nmiHold_ = true;
    if (sequence_ == Sequence::Nmi || cyclesAgo < 3) return;
    NMI = 0;
    nmiHold_ = false;
    programCounter = vectorRead(0xFFFA);
    cycles = 7;                                     // of the sequence, not more
}

void M6502::step(void)
{
    // CPU crash trap (POM2_TRACE_HANG=1): the PC landing in $C000-$C0FF (it
    // executes soft-switch bytes as opcodes), or staying on one address for
    // 200 steps (a JMP-to-self / BRK-to-self spin), is the signature of a
    // corrupted jump/return. Catch the first such PC and dump the trail of the
    // last 512 PCs so we see WHERE the bad jump came from.
    {
        const bool crashTrap = g_crashTrap && diagnostics_;
        if (crashTrap) {
            static const int RN = 512;
            static uint16_t ring[512] = {0};
            static unsigned rpos = 0;
            static bool dumped = false;
            static uint16_t prevPc = 0xFFFF;
            static long sameCount = 0;
            ring[rpos % RN] = programCounter;
            ++rpos;
            const uint16_t pc = programCounter;
            // Trace every entry to the $0080 ZP bank-switch trampoline with the
            // ALTZP state + caller. Normal calls run with ALTZP=0 (main ZP, the
            // only bank the routine was copied to); the fatal call has ALTZP=1
            // → executes empty aux ZP → crash. The caller of that one is the
            // culprit jump.
            if ((pc == 0x0080 || pc == 0x0081) && memory) {
                static int tn = 0;
                if (tn++ < 90) {
                    const uint16_t caller = ring[(rpos + RN - 2) % RN];
                    std::fprintf(stderr,
                        "[TRAMP] enter $%04X ALTZP=%d  caller=$%04X\n",
                        pc, (memory->iieModeFlags() & 0x10) ? 1 : 0, caller);
                }
            }
            // Self-loop detection: PC literally not advancing = a JMP-self /
            // BRK-to-self-vector spin (the real freeze: $0081, $3231, …). Dump
            // EARLY (after 200 identical PCs) so the 512-ring still holds the
            // ~300 PCs BEFORE the loop = the jump that landed in garbage.
            if (pc == prevPc) ++sameCount; else { sameCount = 0; prevPc = pc; }
            const bool selfLoop = (sameCount == 200);
            const bool ioCrash  = (pc >= 0xC000 && pc <= 0xC0FF);
            if ((selfLoop || ioCrash) && !dumped) {
                dumped = true;
                std::fprintf(stderr,
                    "\n*** POM2 %s — PC=$%04X ***\n",
                    selfLoop ? "HANG: PC stuck (self-loop / BRK trap)"
                             : "CPU CRASH (executing $C0xx I/O as code)",
                    pc);
                std::fprintf(stderr,
                    "  A=%02X X=%02X Y=%02X SP=%02X P=%02X\n",
                    getAccumulator(), getXRegister(), getYRegister(),
                    getStackPointer(), getStatusRegister());
                std::fprintf(stderr,
                    "  PC trail (oldest -> newest, %d entries) — find where it left valid code:\n   ",
                    RN);
                for (int i = 0; i < RN; ++i) {
                    std::fprintf(stderr, " %04X", ring[(rpos + i) % RN]);
                    if ((i & 15) == 15) std::fprintf(stderr, "\n   ");
                }
                std::fprintf(stderr, "\n");
                std::fflush(stderr);
            }
        }
    }

    // STP-halted CPU: burn cycles, ignore IRQ/NMI (only RESET wakes,
    // and that's `softReset()` / `hardReset()` clearing `halted`). A WAI
    // wakes on either interrupt line, masked or not, and goes on below.
    if (halted) {
        if (waiting_ && (NMI || irqSourceMask.load(std::memory_order_relaxed) != 0u)) {
            halted = waiting_ = nmiHold_ = false;   // WAI had not ended: its interrupt follows directly
        } else {
            cycles = 2;
            if (memory != nullptr) memory->advanceCycles(cycles);
            return;
        }
    }

    // NMI wins over IRQ. CLI/SEI/PLP update I after the IRQ decision;
    // RTI pulls P early enough for the returned I to take effect here.
    // [A] blargg cpu_interrupts_v2/1-cli_latency, Ricoh 2A03 (NMOS);
    // [A] AppleWin #1303, CLI/SEI with IRQ held on an Enhanced //e.
    // Ordinary instructions still approximate IRQ sampling at the boundary: a line
    // that falls in the last cycle is too late on the chip. [A] gfoot's WDC bus logs
    // (6502.org f=8 t=1797); hoglet, t=1634, 2018-09-10, scope, SY6502A and R65C02P2.
    const auto irqPoll = std::exchange(irqPoll_, IrqPoll::Live);
    int interruptCycles = 0;
    if (NMI && !std::exchange(nmiHold_, false) && !afterOneCycleNop()) {
        cycles = 0;
        handleNMI();
        interruptCycles = cycles;
    } else if ((irqPoll == IrqPoll::Accepted ||
                (irqPoll == IrqPoll::Live && !(statusRegister & Status::I) && getIrqSourceMask())) &&
               !afterOneCycleNop()) {
        cycles = 0;
        handleIRQ();
        interruptCycles = cycles;
    }

    // ── The entry's 7 bus cycles are published BEFORE the handler runs ───
    // A 6502 spends those 7 cycles on the bus (push PCH/PCL/P + the two vector fetches; [A]
    // hoglet67/6502Decoder, dormann_d65c11 capture of a Rockwell R65C02: all 9228 entries) before
    // the handler's first opcode fetch, so by the time that instruction executes the peripherals
    // have already seen them. POM2
    // used to fold them into the single epilogue advance, which left every
    // lazily-synced clock 7 cycles behind the bus for the whole of handler[0]:
    // MockingboardCard/PhasorCard `syncToCpuCycle` (a free-running T1 read at
    // the top of an IRQ handler is exactly the OLDSKOOL / DIX idiom),
    // DiskIICard's SubInstructionScope and Memory's beam position all derive
    // from `cycleCounter + cpu.cycles`. Measured on the t1_irq_phase fixture:
    // the handler's `LDA $C404` saw a delta of 5 where the hardware gives 12
    // (7 entry + 4 for the LDA + the 6522's own -1 read-back).
    //
    // So the entry is advanced here, on its own, and the epilogue then
    // publishes only the instruction's own cycles. `debugHook_ != nullptr`
    // already did exactly this — it ends the step at the vector target so the
    // handler PC is offered to `onInstruction` — and that path was the
    // hardware-correct one all along; the two now AGREE, which is what the
    // t1_irq_phase IRQ case pins (with and without an idle hook).
    //
    // ONE epilogue and ONE exit, deliberately. Written as an early `return`
    // this cost a measured +2.46 % on every workload (32 of 33 paired bench
    // runs, p = 0.00003): a second exit in the hottest function in the
    // emulator, plus a `debugHook_` load on every instruction. Everything
    // added here lives INSIDE the `interruptCycles != 0` test — already in a
    // register, and zero on all but a handful of instructions — so the common
    // path is one predicted-not-taken branch, `executeOpcode()`, and the same
    // single `advanceCycles`. `cycles += interruptCycles` moved after that
    // call so the epilogue publishes the instruction alone while `run()` still
    // gets the full 7 + n budget (pinned by cpu_cycle_count).
    // See docs/PERFORMANCE.md §§ 8-9.
    if (POM2_UNLIKELY(interruptCycles != 0)) {
        if (memory != nullptr) {
            memory->advanceCycles(interruptCycles);
        }
        // An /NMI that fell in those cycles on a 65C02 goes before the
        // handler; a held one after its first instruction, which is next.
        // A loop: the entry of that one can meet another edge, and its hold is
        // spent on the instruction below all the same.
        while (NMI && debugHook_ == nullptr && !std::exchange(nmiHold_, false)) {
            cycles = 0;
            handleNMI();
            memory->advanceCycles(cycles);
            interruptCycles += cycles;
        }
        if (debugHook_ != nullptr) {
            cycles = 0;
            interruptEntered_ = true;
        } else {
            executeOpcode();
        }
    } else {
        executeOpcode();
    }
    if (memory != nullptr) {
        memory->advanceCycles(cycles);
    }
    cycles += interruptCycles;
}

bool M6502::stepDebugged()
{
    // A debugged entry ends the step before the handler's first instruction.
    // An /NMI latched in the entry's cycles knows if it waits for it (setNMI).
    interruptEntered_ = false;
    step();
    return takeInterruptEntered();
}

int M6502::run(int maxCycles)
{
    int cyclesExecuted = 0;
    running = 1;

    // Two loops, chosen ONCE per call. The debugged loop pays a virtual call
    // per instruction, which is the right trade when somebody is watching;
    // the fast loop below is byte-for-byte what it always was, so a session
    // with no debugger attached pays a single predictable branch per
    // 4096-cycle chunk. Measured as unchanged on all three pom2_bench
    // workloads — see docs/PERFORMANCE.md § Debugger hooks.
    if (debugHook_) {
        // A halted CPU idles 2 cycles a step: not instructions (noteHaltedIdle).
        bool toldIdle = false; int lastPc = -1;   // lastPc: the step before, in THIS call
        while (running && cyclesExecuted < maxCycles) {
            const bool idle = halted && !(waiting_ && (NMI || irqSourceMask.load(std::memory_order_relaxed) != 0u));
            if (idle != toldIdle) { debugHook_->noteHaltedIdle(idle, lastPc >= 0 && lastPc != programCounter); toldIdle = idle; }
            // Stop before execution; instrumentation stays off the fast loop.
            if (debugHook_->onInstruction(programCounter)) break;
            const uint16_t pcBefore = programCounter; lastPc = pcBefore;
            if (stepDebugged()) debugHook_->onInterruptEntered(*this, pcBefore, cycles);
            else            debugHook_->onStepCompleted(*this, pcBefore, cycles);
            cyclesExecuted += cycles;
            // A watchpoint fires mid-instruction and cannot un-do the access,
            // so it halts at the first instruction boundary after it. The
            // hook reports that through the same `running` flag stop() uses.
            if (!running) break;
        }
        if (toldIdle) debugHook_->noteHaltedIdle(false, false);
        return cyclesExecuted;
    }

    while (running && cyclesExecuted < maxCycles) {
        step();
        cyclesExecuted += cycles;
    }
    return cyclesExecuted;
}

void M6502::start(void)
{
    running = 1;
}

void M6502::stop(void)
{
    running = 0;
}

