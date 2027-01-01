// POM2 — GPL-3.0-or-later
//
// The undocumented NMOS 6502 opcodes, with their results.
//
// They used to be length- and cycle-correct NOPs that never computed
// anything (and whose writes never reached the bus) — but the //e
// Unenhanced PAL profile is the French Touch corpus machine, and that code
// uses LAX / SAX / SLO for real. Semantics and bus cycles follow [D] MAME
// `src/devices/cpu/m6502/om6502.lst` @ mame0289 (slo_*, rla_*, sre_*, rra_*, sax_*,
// lax_*, dcp_*, isb_*, anc_imm, asr_imm, arr_imm, sbx_imm,
// sbc_imm, sha_*, shx_*, shy_*, shs_*, las_*) and are pinned against
// the Tom Harte SingleStepTests `6502/v1` vectors (tomharte_cpu_test).
//
// The two "unstable" families are modelled the way those vectors (and
// Visual6502) describe them, but for ANE's constant:
//   * ANE ($8B) / LXA ($AB): A is OR'd with a constant first, and the constant
//     is the chip's. ANE: $FF. [A] Two charts made by experiment: Apple Assembly
//     Line, March 1981 (a Synertek 7720), and N. Westgate, 1995 (an unenhanced
//     //e, R6502-40); [A] visual6502 wiki, "6502 Opcode 8B": $FF, stable, on a
//     Rockwell R6502P (8228), but $EE on a MOS 6502 (8402) and 6502B (8207).
//     So $FF is not a constant of the NMOS 6502: it is those charts' chips'.
//     LXA: $EE, the value of [D] SingleStepTests/65x02 6502/v1 ab.json, because
//     the two charts disagree ($FF on the Synertek, $00 on the //e). [F] A given
//     machine's: settled by running both with a known A and X on it.
//   * SHA / SHX / SHY / TAS: the stored value is ANDed with (high byte of
//     the base address + 1); on a page cross the address's high byte is
//     replaced by that value ([D] the same vectors). [A] SHX and TAS without
//     a page cross: both charts above.
//
// Cycle totals are the ones the placeholders already carried (Tom Harte);
// `cycles` is seeded with 1 for the opcode fetch. Each handler advances it to
// the data access's bus cycle, exactly as the documented addressing mode
// does (Abs → 3, ZeroX → 3, IndZeroX → 5, …), and adds the rest after, so a
// device reading the in-flight cycle sees `LAX $C404` at the instant
// `LDA $C404` would be (an RMW, like ASL, puts its read, write-back and write
// on three successive cycles). Adding the whole cost first used to put every undocumented access
// one cycle late, and the RMW ones three (bug hunt 2026-10-27).

#include "M6502.h"
#include "Memory.h"

namespace {
// M6502::discard, which is inline in M6502.cpp.
void dropRead(Memory& m, uint16_t addr)
{
    if (m.discardedReadTells(addr)) m.readDiscarded(addr);
}

enum Kind : int {
    kSLO, kRLA, kSRE, kRRA, kSAX, kLAX, kDCP, kISC,   // the $x3/$x7/$xF rows
    kSHA, kSHX, kSHY, kTAS, kLAS,
    kANC, kALR, kARR, kANE, kLXA, kSBX, kUSBC         // the #imm column
};
constexpr bool isRmw(int k)   { return k == kSLO || k == kRLA || k == kSRE || k == kRRA ||
                                       k == kDCP || k == kISC; }
constexpr bool isStore(int k) { return k == kSAX || k == kSHA || k == kSHX || k == kSHY ||
                                       k == kTAS; }
constexpr uint8_t kAneMagic = 0xFF;
constexpr uint8_t kLxaMagic = 0xEE;
} // namespace

void M6502::undocAt(int kind, uint16_t ea, uint16_t base, bool crossed)
{
    const uint8_t C = statusRegister & Status::C;
    if (isRmw(kind)) {
        const uint8_t v = memory->memRead(ea);
        ++cycles;                             // read k, write-back k+1, write k+2
        rmwSecondBusCycle(ea, v);             // NMOS: the original byte, written back
        ++cycles;
        uint8_t r = v;
        switch (kind) {
        case kSLO: statusRegister = (statusRegister & ~Status::C) | (v >> 7);
                   r = static_cast<uint8_t>(v << 1); break;
        case kRLA: statusRegister = (statusRegister & ~Status::C) | (v >> 7);
                   r = static_cast<uint8_t>((v << 1) | C); break;
        case kSRE: statusRegister = (statusRegister & ~Status::C) | (v & 1);
                   r = static_cast<uint8_t>(v >> 1); break;
        case kRRA: statusRegister = (statusRegister & ~Status::C) | (v & 1);
                   r = static_cast<uint8_t>((v >> 1) | (C << 7)); break;
        case kDCP: r = static_cast<uint8_t>(v - 1); break;
        case kISC: r = static_cast<uint8_t>(v + 1); break;
        }
        memory->memWrite(ea, r);
        switch (kind) {
        case kSLO: accumulator |= r; setStatusRegisterNZ(accumulator); break;
        case kRLA: accumulator &= r; setStatusRegisterNZ(accumulator); break;
        case kSRE: accumulator ^= r; setStatusRegisterNZ(accumulator); break;
        case kRRA: adcValue(r); break;
        case kDCP:
            if (accumulator >= r) statusRegister |= Status::C;
            else                  statusRegister &= ~Status::C;
            setStatusRegisterNZ(static_cast<uint8_t>(accumulator - r));
            break;
        case kISC: sbcValue(r); break;
        }
        return;
    }
    if (isStore(kind)) {
        const uint8_t h1 = static_cast<uint8_t>((base >> 8) + 1);
        uint8_t v = 0;
        switch (kind) {
        case kSAX: memory->memWrite(ea, accumulator & xRegister); return;
        case kSHA: v = accumulator & xRegister & h1; break;
        case kSHX: v = xRegister & h1; break;
        case kSHY: v = yRegister & h1; break;
        case kTAS: stackPointer = accumulator & xRegister; v = stackPointer & h1; break;
        }
        if (crossed) ea = static_cast<uint16_t>((v << 8) | (ea & 0x00FF));
        memory->memWrite(ea, v);
        return;
    }
    const uint8_t v = memory->memRead(ea);
    if (kind == kLAX) {
        accumulator = xRegister = v;
    } else {                                  // kLAS
        accumulator = xRegister = stackPointer = static_cast<uint8_t>(v & stackPointer);
    }
    setStatusRegisterNZ(accumulator);
}

template <int Kind> void M6502::UndocZp()
{
    const uint16_t ea = memory->memRead(programCounter++);
    cycles += 1;                              // access at 2, as LDA/ASL zp
    undocAt(Kind, ea, ea, false);
    cycles += 1;                              // (an RMW spent two inside undocAt)
}

template <int Kind, bool Y> void M6502::UndocZpI()
{
    const uint16_t ea = indexedZeroPage(Y ? yRegister : xRegister);
    undocAt(Kind, ea, ea, false);
    cycles += 1;                              // (an RMW spent two inside undocAt)
}

template <int Kind> void M6502::UndocAbs()
{
    const uint16_t ea = vectorRead(programCounter);
    programCounter += 2;
    undocAt(Kind, ea, ea, false);             // access at 3, as Abs
    cycles += 1;                              // (an RMW spent two inside undocAt)
}

template <int Kind, bool Y> void M6502::UndocAbsI()
{
    const uint16_t base = vectorRead(programCounter);
    programCounter += 2;
    const uint16_t ea = static_cast<uint16_t>(base + (Y ? yRegister : xRegister));
    const bool crossed = (base & 0xFF00) != (ea & 0xFF00);
    const bool reads = !isRmw(Kind) && !isStore(Kind);
    // Access at 3 (+1 crossed) for a read, 4 for a store or an RMW, as
    // AbsX / WAbsX / RmwAbsX.
    cycles += !reads || crossed ? 1 : 0;
    nmosIndexDummyRead(base, ea, /*always=*/!reads);
    undocAt(Kind, ea, base, crossed);
    cycles += 1;                              // (an RMW spent two inside undocAt)
}

template <int Kind> void M6502::UndocIndX()
{
    IndZeroX();
    undocAt(Kind, op, op, false);
    cycles += 1;                              // (an RMW spent two inside undocAt)
}

template <int Kind> void M6502::UndocIndY()
{
    const uint16_t base = zeroPagePointer();
    const uint16_t ea = static_cast<uint16_t>(base + yRegister);
    const bool crossed = (base & 0xFF00) != (ea & 0xFF00);
    const bool reads = !isRmw(Kind) && !isStore(Kind);
    // Access at 4 (+1 crossed) for a read, 5 for a store or an RMW.
    cycles += !reads || crossed ? 1 : 0;
    nmosIndexDummyRead(base, ea, /*always=*/!reads);
    undocAt(Kind, ea, base, crossed);
    cycles += 1;                              // (an RMW spent two inside undocAt)
}

template <int Kind> void M6502::UndocImm()
{
    const uint8_t v = memory->memRead(programCounter++);
    cycles += 1;
    switch (Kind) {
    case kANC:
        accumulator &= v;
        setStatusRegisterNZ(accumulator);
        statusRegister = (statusRegister & ~Status::C) | (accumulator >> 7);
        break;
    case kALR:
        accumulator &= v;
        statusRegister = (statusRegister & ~Status::C) | (accumulator & 1);
        accumulator >>= 1;
        setStatusRegisterNZ(accumulator);
        break;
    case kARR: {
        // MAME `arr_imm` / do_arr: the AND, then ROR through C; in decimal
        // mode the result is BCD-fixed and C/V come from the AND.
        const uint8_t t = accumulator & v;
        const uint8_t c = statusRegister & Status::C;
        accumulator = static_cast<uint8_t>((t >> 1) | (c << 7));
        if (!(statusRegister & Status::D)) {
            setStatusRegisterNZ(accumulator);
            statusRegister = (statusRegister & ~(Status::C | Status::V)) |
                             ((accumulator & 0x40) ? Status::C : 0) |
                             (((accumulator ^ (accumulator << 1)) & 0x40) ? Status::V : 0);
        } else {
            setStatusRegisterNZ(accumulator);
            statusRegister = (statusRegister & ~Status::V) |
                             (((t ^ accumulator) & 0x40) ? Status::V : 0);
            if ((t & 0x0F) + (t & 0x01) > 5)
                accumulator = static_cast<uint8_t>((accumulator & 0xF0) | ((accumulator + 6) & 0x0F));
            if ((t & 0xF0) + (t & 0x10) > 0x50) {
                accumulator = static_cast<uint8_t>(accumulator + 0x60);
                statusRegister |= Status::C;
            } else {
                statusRegister &= ~Status::C;
            }
        }
        break;
    }
    case kANE:
        accumulator = static_cast<uint8_t>((accumulator | kAneMagic) & xRegister & v);
        setStatusRegisterNZ(accumulator);
        break;
    case kLXA:
        accumulator = xRegister = static_cast<uint8_t>((accumulator | kLxaMagic) & v);
        setStatusRegisterNZ(accumulator);
        break;
    case kSBX: {
        const uint8_t t = accumulator & xRegister;
        if (t >= v) statusRegister |= Status::C; else statusRegister &= ~Status::C;
        xRegister = static_cast<uint8_t>(t - v);
        setStatusRegisterNZ(xRegister);
        break;
    }
    case kUSBC:
        sbcValue(v);
        break;
    }
}

void M6502::installNmosUndocumented()
{
    auto set = [this](int opc, void (M6502::*fn)()) { opcodeTable[opc] = OpcodeEntry{fn, nullptr}; };
    // The eight-row families, opcode = row << 5 | column. Row 4 is SAX, its
    // indexed-by-Y forms SHA; row 5 LAX / LAS. Each row's column set is the
    // same shape, so it is spelled once per Kind.
#define POM2_UNDOC_ROW(row, K)                                         \
    set((row << 5) | 0x03, &M6502::UndocIndX<K>);                       \
    set((row << 5) | 0x07, &M6502::UndocZp<K>);                         \
    set((row << 5) | 0x0F, &M6502::UndocAbs<K>);
    POM2_UNDOC_ROW(0, kSLO) POM2_UNDOC_ROW(1, kRLA) POM2_UNDOC_ROW(2, kSRE)
    POM2_UNDOC_ROW(3, kRRA) POM2_UNDOC_ROW(4, kSAX) POM2_UNDOC_ROW(5, kLAX)
    POM2_UNDOC_ROW(6, kDCP) POM2_UNDOC_ROW(7, kISC)
#undef POM2_UNDOC_ROW
#define POM2_UNDOC_RMW(row, K)                                         \
    set((row << 5) | 0x13, &M6502::UndocIndY<K>);                       \
    set((row << 5) | 0x17, &M6502::UndocZpI<K, false>);                 \
    set((row << 5) | 0x1B, &M6502::UndocAbsI<K, true>);                 \
    set((row << 5) | 0x1F, &M6502::UndocAbsI<K, false>);
    POM2_UNDOC_RMW(0, kSLO) POM2_UNDOC_RMW(1, kRLA) POM2_UNDOC_RMW(2, kSRE)
    POM2_UNDOC_RMW(3, kRRA) POM2_UNDOC_RMW(6, kDCP) POM2_UNDOC_RMW(7, kISC)
#undef POM2_UNDOC_RMW
    // Row 4 ($8x/$9x): SAX zp,Y, then the unstable stores.
    set(0x93, &M6502::UndocIndY<kSHA>);
    set(0x97, &M6502::UndocZpI<kSAX, true>);
    set(0x9B, &M6502::UndocAbsI<kTAS, true>);
    set(0x9C, &M6502::UndocAbsI<kSHY, false>);
    set(0x9E, &M6502::UndocAbsI<kSHX, true>);
    set(0x9F, &M6502::UndocAbsI<kSHA, true>);
    // Row 5 ($Ax/$Bx): LAX reads by Y where the documented loads read by X.
    set(0xB3, &M6502::UndocIndY<kLAX>);
    set(0xB7, &M6502::UndocZpI<kLAX, true>);
    set(0xBB, &M6502::UndocAbsI<kLAS, true>);
    set(0xBF, &M6502::UndocAbsI<kLAX, true>);
    // The #imm column.
    set(0x0B, &M6502::UndocImm<kANC>);
    set(0x2B, &M6502::UndocImm<kANC>);
    set(0x4B, &M6502::UndocImm<kALR>);
    set(0x6B, &M6502::UndocImm<kARR>);
    set(0x8B, &M6502::UndocImm<kANE>);
    set(0xAB, &M6502::UndocImm<kLXA>);
    set(0xCB, &M6502::UndocImm<kSBX>);
    set(0xEB, &M6502::UndocImm<kUSBC>);
}

void M6502::Unoff1(void)
{
    // NMOS 1-byte undocumented NOPs ($1A/$3A/$5A/$7A/$DA/$FA): 2 cycles
    // ([D] MAME `om6502.lst:953-955 @ mame0289` `nop_imp`). Distinct from the 65C02
    // 1-cycle reserved NOPs (Unoff).
    dropRead(*memory, programCounter);
    cycles += 1;
}

void M6502::Unoff2(void)
{
    dropRead(*memory, programCounter);
    programCounter++;
    cycles += 2;
}

void M6502::Unoff3(void)
{
    programCounter += 2;
    cycles += 4;
}

// Cycle-accurate undocumented-NOP variants (cycles seeded to 1 for the fetch
// in executeOpcode, so these add total-1). The byte counts were already
// correct via Unoff2/Unoff3; these only fix the cycle totals for the few
// undoc opcodes whose timing differs from the generic 2-byte-3 / 3-byte-5.
void M6502::UnoffImm(void)   // 2 bytes, 2 cycles: NOP #imm, on both parts
{
    dropRead(*memory, programCounter);
    programCounter++;
    cycles += 1;
}
void M6502::UnoffZpX(void)   // 2 bytes, 4 cycles: NOP zp,X ($54/$D4/$F4)
{
    dropRead(*memory, programCounter);
    programCounter++;
    cycles += 3;
}
// An undocumented opcode whose addressing mode ends in a data READ really
// does perform that read on silicon — the "NOP" is only in the RESULT. On an
// Apple II the effective address can be a soft switch, so `NOP $C030` ($0C)
// clicks the speaker, `LAX $C0EC` ($AF) advances the Disk II data latch and
// `NOP $C083,X` touches the Language Card, exactly like their documented
// siblings. POM2 modelled these as length- and cycle-correct NOPs that never
// touched the bus at all, which is a bigger hole than the missing indexed
// dummy read fixed in bug hunt #8 (that one lost a SECOND access; this one
// loses the only one). Same rule, same witness: cycle counts do not move, the
// soft-switch side effect does. The LAX/SAX/RMW/store forms now live in
// M6502_Undoc.cpp with their real results. MAME `om6502.lst` nop_aba /
// nop_abx / lax_*, `ow65c02.lst` nop_c_abx ($DC/$FC; it reads base+X, POM2
// the base). [A] hoglet67/6502Decoder, dormann_d65c11, Rockwell R65C02P2:
// DC C8 C8 with X=1 reads $60, the byte of BBC OS 1.20 at $C8C8; $C8C9 holds
// $D0. So X is not added, and the operand ($C8) is not re-read. [A] J. Laughton,
// "KimKlone: Op-Code Mapping" (part not named): "2 op-codes for LDD Absolute (DC FC)"; Clark/
// Laughton, 6502.org "65C02 Opcodes" §9 note i, the same. [B] NCR65C02, 1985 NCR
// data book p. 427, and WDC Table 7-1: 3 bytes, 4 cycles. [D] SingleStepTests/65x02
// @ 2f6980a2 wdc65c02/v1 fc.json re-reads the high operand. [B] NCR and Rockwell
// alike: Sather, Understanding the Apple IIe, Table 4.4 p. 4-28 (page image), ABS.
void M6502::UnoffAbs4(void)  // 3 bytes, 4 cycles: NOP abs ($0C on NMOS, $DC/$FC on CMOS)
{
    const uint16_t ea = vectorRead(programCounter);
    programCounter += 2;
    (void)memory->memRead(ea);          // bus cycle 3, as LDA abs
    cycles += 1;
}
void M6502::UnoffAbsX(void)  // 3 bytes, 4+p cycles: NOP abs,X (NMOS TOP)
{
    // MAME om6502 nop_abx: the undocumented NOP abs,X still performs the
    // indexed read, so it pays the +1 page-cross penalty like every other
    // abs,X read. POM2 charged a flat 4 for $1C/$3C/$5C/$7C/$DC/$FC,
    // drifting one cycle whenever the index crossed a page — the same
    // drift class as the Mr. Robot RWTS bug.
    const uint16_t base = vectorRead(programCounter);
    programCounter += 2;
    const uint16_t ea = static_cast<uint16_t>(base + xRegister);
    // The read lands where LDA abs,X's does.
    if ((base & 0xFF00) != (ea & 0xFF00)) cycles++;
    nmosIndexDummyRead(base, ea, /*always=*/false);
    (void)memory->memRead(ea);          // NOP abs,X really reads — see UnoffAbs4
    cycles += 1;
}
void M6502::Unoff5C(void)    // 3 bytes, 8 cycles: the 65C02 oddball $5C
{
    // [A] Sorbus CPU Detection, 65C02 and 65SC02 traces: 5C 15 00
    // fetches both operands, reads $FF15 and then $FFFF four times.
    // [A] hoglet67/6502Decoder, dormann captures, R65C02P2 and 65C12: 5C C8 C8
    // with X=1 and 5C EA EA return the bytes of $FFC8 and $FFEA, then $FFFF's
    // four times (addresses inferred from the data: no address lines). The high
    // operand and X play no part. [A] 8 cycles on a W65C02S6TQG-14 (S. Cadot,
    // SingleStepTests/65x02 issue #12, 2024-12-15). [B] NCR65C02, 1985 NCR data
    // book p. 427: 3 bytes, 8 cycles. [B] These addresses on the NCR part too:
    // Sather, Understanding the Apple IIe, Table 4.3 row 37 p. 4-27 (page image).
    const uint16_t operand = vectorRead(programCounter);
    programCounter += 2;
    (void)memory->memRead(0xFF00 | (operand & 0xFF));
    ++cycles;
    for (int i = 0; i < 4; ++i) {
        (void)memory->memRead(0xFFFF);
        ++cycles;
    }
}
// The 65C02's one-byte, one-cycle NOPs ($x3, $xB; on an NCR part $x7, $xF, $CB
// and $DB too: [B] 1985 NCR data book p. 427; [A] a BBC 65C12 runs the 32 $x7/$xF
// so, hoglet67/6502Decoder dormann_d65c10). The fetch is the whole of it, and it
// seeds `cycles` to 1.
//
// No interrupt sequence begins right after one: it "attaches or merges" with
// the next instruction, a string of them too, and an IRQ or NMI waits for the
// first longer one to end. The other undefined NOPs do not do it.
// [A] Jeff Laughton's experiments on a Rockwell 65C02 (6502.org, "65C02
//     Opcodes" § 9 @ 37f38e62; forum t=1945, 2011-10-07, names the part and
//     finds its NOPs the same as WDC's).
// [F] The NCR part of a //e: the same, not measured. Settled by: the
//     Mockingboard's T1 IRQ over a page of $03, the pushed PC read back.
//
// The cycle it ends on is noted, and read only when an interrupt waits: no
// other instruction has to clear anything.
void M6502::Unoff(void)
{
    oneCycleNopEnd_ = memory->getCycleCounter() + static_cast<uint64_t>(cycles);   // 1, or more from $C100-$CFFF under a TransWarp
}
bool M6502::afterOneCycleNop() const
{
    return memory != nullptr && memory->getCycleCounter() == oneCycleNopEnd_;
}
void M6502::setAfterOneCycleNop(bool on)
{
    oneCycleNopEnd_ = on && memory != nullptr ? memory->getCycleCounter() : kNoCycle;
}
