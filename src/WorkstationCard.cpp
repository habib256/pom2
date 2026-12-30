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

// WorkstationCard — see the header for the card's map and where every line
// of it came from.

#include "WorkstationCard.h"

#include "ByteIO.h"
#include "CpuClock.h"
#include "Logger.h"
#include "Utf8Path.h"

#include <algorithm>
#include <cstring>
#include <fstream>

namespace pom2 {

namespace {
constexpr uint32_t kSnapshotMagic   = 0x57534B31u;  // "WSK1"
constexpr uint8_t  kSnapshotVersion = 2;
// The replay pacing's tag: the card CPU's debt, the host → card clock
// remainder, the card bus's cycle counter and the CPU's interrupt decision
// (appendReplayPacing).
constexpr char     kPacingTag[4]    = { 'W', 'S', 'K', 'p' };
} // namespace

WorkstationCard::WorkstationCard(int slot)
    : slot_(slot)
    , ram_(kRamBytes, 0)
{
    // [A] PCLK is U10's Φ2 on the board, not this crystal; 3.6864 MHz is a
    //     stand-in that is also tick()'s unit, and no rate the firmware
    //     programs reads it (kSccClockHz, in the header).
    scc_.setPclk(kSccClockHz);
    scc_.setRtxc(Scc8530Device::CHAN_A, kSccClockHz);
    scc_.setRtxc(Scc8530Device::CHAN_B, kSccClockHz);
    scc_.setIntCallback([this](bool asserted) {
        sccInt_ = asserted;
        updateIrqLine();
    });
}

WorkstationCard::~WorkstationCard()
{
    // The CPU holds a bare pointer to the Memory; tear down in order, and
    // detach the bus first so nothing can reach a half-destroyed card.
    if (cardMem_) cardMem_->setForeignBus(nullptr);
    cardCpu_.reset();
    cardMem_.reset();
    bus_.reset();
}

bool WorkstationCard::loadRom(const std::string& path)
{
    std::ifstream f(pom2::fsPath(path), std::ios::binary);
    if (!f.good()) return false;

    // One byte over, so an OVERSIZED file is refused as well as a short
    // one: the first 64 KiB of a larger file is not the card's EPROM, and it
    // would be handed to the card's own 65C02 to execute (bug hunt
    // 2026-11-18 round 2).
    std::vector<uint8_t> image(kRomBytes + 1, 0);
    f.read(reinterpret_cast<char*>(image.data()),
           static_cast<std::streamsize>(image.size()));
    if (f.gcount() != static_cast<std::streamsize>(kRomBytes)) {
        log().warn("Workstation",
                   "ROM " + path + " is not a 64 KiB dump — card not plugged");
        return false;
    }
    image.resize(kRomBytes);
    return installRom(std::move(image));
}

bool WorkstationCard::installRom(std::vector<uint8_t> image)
{
    if (image.size() != kRomBytes) return false;
    rom_ = std::move(image);
    romLoaded_ = true;
    startCardCpu();
    return true;
}

// The card's CPU is a second `M6502` over a private `Memory` switched into
// foreign-bus mode. `Memory` is what `M6502` reaches memory through, and
// giving the CPU a bus abstraction of its own would have cost the Apple II's
// hot path 7-16 % (PERFORMANCE §§ 8.2 / 8.5) — so the card borrows the
// mechanism that already exists and pays nothing for it.
void WorkstationCard::startCardCpu()
{
    if (!romLoaded_) return;

    bus_     = std::make_unique<Bus>(*this);
    cardMem_ = std::make_unique<Memory>();
    cardMem_->setForeignBus(bus_.get());
    cardCpu_ = std::make_unique<M6502>(cardMem_.get());
    cardCpu_->setDiagnostics(false);   // the env traces are the Apple's CPU's
    // [C] 341-0358-A: the card is a 65C02 board, its firmware is full of STZ / BRA / TSB.
    cardCpu_->setCpuMode(M6502::CpuMode::CMOS);
    // The board carries a G65SC02P-3 (docs/audits/reset-wiring-2026-11-29.md):
    // no Rockwell or WDC opcodes ([B] GTE 1987 data book p. 1-11).
    cardCpu_->setNcr65C02(true);
    // Plugging a card is powering it: its RAM starts from the power-on
    // stand-in, not from whatever a previous loadRom left there.
    onPowerCycle();
}

void WorkstationCard::onPlug()
{
    if (!romLoaded_)
        log().warn("Workstation",
                   "no firmware loaded — the card is inert (see RomCatalog)");
}

// THE BUS RESET, and only what it reaches (audit
// docs/audits/reset-wiring-2026-11-29.md § 1).
//
// [A] markadev AppleII-RevEng, Apple-II-Workstation-Card/Schematic.pdf
//     @ c36f316b (a trace of a real 820-0204-B), sheet 1 "Reset": edge pin
//     31 → U19 TL7705ACP RESIN; U19's output ~{LRESET} drives U10 65SC02
//     pin 40, U15 74HCT175 /MR (the soft-switch latch) and ASIC U11 pin 34.
//     Nothing else on the board has a reset input — in particular NOT the
//     SRAMs (U6 and U7, both HY6264LP-10). So the card's RAM SURVIVES a Ctrl-Reset.
// [C] And the firmware counts on that. 341-0358-A $C0F9: `LDA $01FC /
//     EOR #$A5 / EOR $01FD / BNE $C106 / JMP ($01FB)` — the Apple II
//     power-up-byte idiom: a valid mark takes the warm path through the
//     vector at $01FB, a bad one the cold path at $C106, which writes the
//     vector ($C118) and the mark. It also saves $084E and $0AE4 on the
//     stack around its RAM test ($C13C-$C143, restored $C176-$C17B): two
//     bytes meant to outlive a reset of the card. Until 2026-11-29 this
//     function zeroed all 28 KiB, so every reset was a cold start and those
//     bytes were lost; the wipe now belongs to onPowerCycle alone.
// [B] TI TL77xxA data sheet SLVS028K § 8.3.2: the supervisor holds its
//     output td = 1.3e4 × CT after RESIN rises, CT = C19 0.1 µF → 1.3 ms.
//     NOT modelled: the card CPU restarts with the host. Add the delay only
//     if a host routine is ever seen racing the card's $0200 page copy.
// [F] Whether ASIC U11 pin 34 can itself DRIVE ~{LRESET} (U19's output is
//     open-collector with a pull-up), i.e. whether the host has a way to
//     reset the card CPU. Settled by: a scope on U19 pin 5 while the host
//     writes each $C0n0-$C0nF on a real card.
void WorkstationCard::onReset()
{
    if (!cardCpu_) return;

    // [F] What ASIC U11 clears at ~{LRESET} — the $7000-$7B00 latches, the
    //     interval timer, the entropy counter — is not visible on the trace.
    //     Cleared as a stand-in; the firmware rewrites $7000, $7800, $7900,
    //     $7A00 and $7B00 in its POST on both paths anyway. Settled by:
    //     reading each latch through the firmware right after a Ctrl-Reset
    //     on a real card.
    latch_.fill(0);
    // [F] $7A00 at reset: 2 here, the firmware's own value. [C] It writes the
    //     boot bytes a scanning host reads ($C0C4-$C0D3) before it sets $7A00.
    latch_[0xA] = static_cast<uint8_t>(kSharedPage >> 8);
    // [F] $C0n0 at reset. [C] The page writes $71 before each JMP $CC00.
    latch_[kHostWindowLatch] = 0x71;
    // [A] markadev trace @ c36f316b: ~{LRESET} → U15 74HCT175 /MR. Q1 = 0
    //     forces MA15 high (Q1 → 2N3906 pull-up), the upper half of the
    //     27512 — the half whose vector table the card boots from.
    //     U15 is $7000, not $7C00: its D0-D3 are SRAM A13, ROM A15 and two
    //     LEDs, and [C] the firmware ORs LED bits into $7000 ($EFD6) over a
    //     base of 3, or 2 with 8 KB SRAMs ($C061-$C0B3). $7C00 is the ASIC's.
    romBase_    = 0x8000;
    timerAcc_   = 0;
    cpuDebt_    = 0;
    timerFlag_  = false;
    sccInt_     = false;
    sccAcc_     = 0;
    postFailed_ = false;
    entropy_    = 0;
    cardAcc_    = 0;
    strobes_.clear();
    // [F] The Z85C30 has no RESET pin; its /RD and /WR come from the ASIC,
    //     and the trace cannot tell whether the ASIC pulls both low at once
    //     during ~{LRESET} (the Z8530's hardware-reset condition). Reset as
    //     a stand-in: harmless, because [C] the firmware issues WR9 = $C0
    //     (Force Hardware Reset) itself on both paths ($C144 JSR $F0A7,
    //     table at $F0D5), so the chip is in the same state after $F0A7
    //     either way. Settled by: a two-channel scope on the Z85C30's /RD
    //     and /WR during a Ctrl-Reset.
    scc_.reset();
    // The SCC's callback fires only on a CHANGE of its own output, and the
    // CPU's reset keeps its source mask (devices release their own line): a
    // timer flag up at reset would leave /IRQ held with no source.
    updateIrqLine();
    updateHostIrq();

    // [A] markadev trace @ c36f316b: ~{LRESET} → U10 G65SC02 pin 40.
    //     So this is a CPU RESET, the sequence M6502::softReset models
    //     (vector, I set, D cleared on a 65C02, SP walked down by three with
    //     no stack write — its sources are there), not a register wipe:
    //     A/X/Y survive and SP only moves down from where the firmware left
    //     it (at or below $FA), so the pushes before $C0F9 land below the
    //     warm-start mark at $01FB-$01FD. The register stand-in for power-on
    //     is onPowerCycle's, applied before it calls here. The vector is taken
    //     through the bus, which is already live, so the PC is the dump's
    //     own RESET vector ($C000).
    cardCpu_->softReset();
    cardCpu_->start();
    started_ = true;
}

// Power off and on: what the RESET line does not reach but power loss does.
void WorkstationCard::onPowerCycle()
{
    if (!cardCpu_) return;
    // [F] SRAM power-up content is undefined. Zeros are a deterministic
    //     stand-in, and they fail the firmware's warm-start mark
    //     (0 ^ $A5 ^ 0 ≠ 0), so a power-on takes the cold path at $C106 —
    //     as it would on any power-up pattern that does not happen to hold
    //     a valid mark (MAME's 00 FF fill fails it too). Not worth settling:
    //     the firmware never depends on the content.
    std::fill(ram_.begin(), ram_.end(), uint8_t{0});
    // [F] POM2's power-on register state (A = X = Y = 0, SP = $FF); a real
    //     65C02 powers up with them undefined. onReset then applies the
    //     RESET sequence on top, as the TL7705's power-on reset does.
    cardCpu_->hardReset();
    onReset();
}

// ─────────────────────────────────────────────────────────────────────────
//  The card CPU's bus
// ─────────────────────────────────────────────────────────────────────────

uint8_t WorkstationCard::busRead(uint16_t addr)
{
    if (addr < kRamBytes)  return ram_[addr];
    if (addr < 0x8000) {
        // [F] An SCC access stretches the card's cycle (kSccAccessWaitCycles).
        if ((addr & 0xFF00) == 0x7500) busStall_ += sccWait_;
        return ioRead(addr);
    }
    return rom_[romBase_ + (addr - 0x8000)];
}

void WorkstationCard::busWrite(uint16_t addr, uint8_t value)
{
    if (addr < kRamBytes) { ram_[addr] = value; return; }
    if (addr < 0x8000) {
        if ((addr & 0xFF00) == 0x7500) busStall_ += sccWait_;   // as busRead
        ioWrite(addr, value);
        return;
    }
    // $8000-$FFFF is ROM. The firmware never writes there — checked over
    // millions of instructions by `scc8530_workstation_firmware` — so a
    // write here means the map is wrong, not that the guest is being
    // clever. Drop it the way the silicon would.
}

uint8_t WorkstationCard::ioRead(uint16_t addr)
{
    const uint8_t sel = static_cast<uint8_t>((addr >> 8) & 0x0F);
    switch (sel) {
    case 0x5:   // SCC, A1 = A//B and A0 = D//C
        return scc_.readAbDc(static_cast<uint8_t>(addr & 3));
    case 0x2:   // [F] an input of unknown source, see the header map
        return entropy_;
    case 0xA:   // five bits wide — the POST checks exactly this
        return static_cast<uint8_t>(latch_[0xA] & 0x1F);
    case 0xB:   // latch + the interval timer's interrupt flag in bit 6
        return static_cast<uint8_t>((latch_[0xB] & 0xBF) |
                                    (timerFlag_ ? 0x40 : 0x00));
    default:
        return latch_[sel];
    }
}

void WorkstationCard::ioWrite(uint16_t addr, uint8_t value)
{
    const uint8_t sel = static_cast<uint8_t>((addr >> 8) & 0x0F);
    switch (sel) {
    case 0x5:
        scc_.writeAbDc(static_cast<uint8_t>(addr & 3), value);
        return;
    case 0xB:
        // The flag lives in the timer, not in the latch, so a read-modify-
        // write cannot smuggle it back in. Bit 0 written high is the
        // acknowledge strobe ($EDC2: LDA #$01 / TRB $7B00 / TSB $7B00).
        latch_[0xB] = static_cast<uint8_t>(value & 0xBF);
        if (value & 0x01) {
            timerFlag_ = false;
            updateIrqLine();
        }
        updateHostIrq();
        return;
    case 0xC:
        // ROM bank select. [C] 341-0358-A: bit 1 picks the half, home value 0
        // ($C031, $C066), 2 for the far-call trampoline ($C06B; ROM copy $D1B4).
        latch_[0xC] = value;
        romBase_ = (value & 0x02) ? 0x0000u : 0x8000u;
        return;
    default:
        latch_[sel] = value;
        return;
    }
}

void WorkstationCard::updateIrqLine()
{
    if (!cardCpu_) return;
    // The card's two interrupt sources are wire-OR'd onto its own /IRQ:
    // source 1 is the interval timer, source 2 the SCC. Anything else the
    // handler sees it counts as spurious ($EE07).
    cardCpu_->setIrqLine(1, timerFlag_);
    cardCpu_->setIrqLine(2, sccInt_);
}

// ─────────────────────────────────────────────────────────────────────────
//  Pacing
// ─────────────────────────────────────────────────────────────────────────

void WorkstationCard::setCpuClock(double hz)
{
    // The card runs standardClockHz_ / cpuClockHz_ of its own cycles per
    // host cycle, so a clock no machine runs at is refused and the last one
    // kept, as on the Z80 cards (ApplicardCard::setCpuClock): at 1 Hz (a
    // damaged recording's clock entry) one host cycle owed a million card
    // cycles, and below 1 Hz the integer clock was 0, a division by zero.
    if (hz >= 1e5 && hz <= 1e9) cpuClockHz_ = static_cast<uint64_t>(hz);
}

void WorkstationCard::setStandardClock(double hz)
{
    if (hz > 0.0) standardClockHz_ = static_cast<uint64_t>(hz);
}

void WorkstationCard::advanceCycles(int cycles)
{
    if (!cardCpu_ || cycles <= 0) return;

    // THE CARD'S CLOCK (2026-12-17). The 65C02 runs at Q3, twice Φ0:
    // [A] the 820-0204-B trace (kCardCyclesPerBusCycle, in the header), and
    // [C] the firmware's LocalTalk transmit loop cannot keep up at Φ0. Q3
    // alone is too fast for the POST, though: its 255-character SCC
    // loopback in 8000 polls closes only below about 1.99 × Φ0 on NTSC, so
    // something on the board stretches the card's cycles. POM2 charges
    // kSccAccessWaitCycles per SCC access — [F] in size and mechanism, [C]
    // bracketed 1..4 by the POST and the transmit loop; what would settle it
    // is in the header. The timer counts the bus clock (kTimerPeriodCycles,
    // [C] the $EDBD cascade).
    //
    // THE SLICE IS NOT AN OPTIMISATION KNOB. The slot bus hands out one host
    // instruction's cycles (2-7) at a time — up to 4096 in a test harness —
    // and running the CPU for a long span before the SCC
    // moves at all makes the chip stand still for four byte-times while the
    // firmware burns its poll budget waiting — the self-test then fails on
    // a timeout that no real card would see (the 4096-cycle grain, before
    // slicing). A kSliceCycles slice is 24 card cycles at Q3, under one
    // 31-cycle poll iteration. How wide it may grow was not measured: under
    // a 0.2 MHz host (a FASTChip at its slowest) a slice is ~120 card
    // cycles, a fraction of one byte time, and the POST still passes
    // (`workstation_card_smoke`, 2026-12-22).
    int remaining = cycles;
    while (remaining > 0) {
        const int slice = remaining < kSliceCycles ? remaining : kSliceCycles;
        remaining -= slice;

        // The card's own 65C02 and timer do not run off the host's
        // accelerated clock: the card takes the bus's Q3 (see above), which
        // no accelerator touches, so under a 4 MHz Zip or TransWarp the host
        // hands out ~2 cycles per card cycle. Running the card off the host's
        // cycles ran it ~4x fast against its SCC (which is scaled below), and
        // the POST's loopback poll failed, halting the card at $C174 (bug
        // hunt 2026-10-23).
        cardAcc_ += static_cast<uint64_t>(slice) * standardClockHz_ *
                    kCardCyclesPerBusCycle;
        const int cardSlice = static_cast<int>(cardAcc_ / cpuClockHz_);
        cardAcc_ %= cpuClockHz_;

        // A WAI-parked core must keep being stepped: step()'s halted branch
        // is what wakes it when the timer or the SCC raises IRQ. Skipping it
        // left the card asleep for good. STP (code 1) stays parked.
        if (!cardCpu_->isHalted() || cardCpu_->haltCode() == 2) {
            // `run(n)` finishes the instruction it is inside, so it returns
            // n..n+6; the surplus is DEBT against the next slice, not free
            // card time. Dropping it made the card's clock a function of the
            // caller's granularity — and the caller is `M6502::step()`, one
            // call per host instruction. See `cpuDebt_` in the header.
            // The SCC waits the run incurs (busRead/busWrite) are card time
            // too, owed like the overshoot. The clamp only bites on a clock
            // pair no machine runs (host clock far below the standard one):
            // it keeps the debt inside what a session and a rewind frame
            // accept (loadReplayPacing).
            const int want = cardSlice - cpuDebt_;
            if (want > 0) {
                busStall_ = 0;
                const int ran = cardCpu_->run(want);
                cpuDebt_ = (ran > want ? ran - want : 0) + busStall_;
                busStall_ = 0;
                if (cpuDebt_ > kMaxCpuDebt) cpuDebt_ = kMaxCpuDebt;
            } else {
                cpuDebt_ -= cardSlice;
                if (cpuDebt_ < 0) cpuDebt_ = 0;
            }
        }

        // [C] 341-0358-A $C14A-$C174: the firmware halts itself at $C174 when its self-test fails.
        // Record that rather than spinning: `postPassed()` is what asks.
        if (cardCpu_->getProgramCounter() == kPostHaltPc) postFailed_ = true;

        // The SCC has its own crystal; scale exactly, remainder kept.
        sccAcc_ += static_cast<uint64_t>(slice) * kSccClockHz;
        scc_.tick(sccAcc_ / cpuClockHz_);
        sccAcc_ %= cpuClockHz_;

        // Interval timer, and the free-running byte $7200 answers with.
        entropy_ = static_cast<uint8_t>(entropy_ + cardSlice);
        timerAcc_ += cardSlice;
        while (timerAcc_ >= kTimerPeriodCycles) {
            timerAcc_ -= kTimerPeriodCycles;
            if (!timerFlag_) {
                timerFlag_ = true;
                updateIrqLine();
            }
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────
//  The Apple II side
// ─────────────────────────────────────────────────────────────────────────

// $Cn00-$CnFF is a window onto card RAM, page $7A00 ($0200) — read AND write.
// The driver depends on the write half: its own $Cn00 code sets $FB/$FC to
// $Cn00 and then stores through it (`$C80C: STA ($FB),Y`).
uint8_t WorkstationCard::slotRomRead(uint8_t low8)
{
    if (!romLoaded_) return 0xFF;
    return ram_[hostPage() + low8];
}

void WorkstationCard::slotRomWrite(uint8_t low8, uint8_t v)
{
    if (!romLoaded_) return;
    ram_[hostPage() + low8] = v;
}

// "ATLK" at $CnF9-$CnFC. This is the card's identity on the Apple II bus:
// $Cn05/$Cn07 ($03/$3C) only say "bootable", which a disk controller says
// too, so software — CardCat included — finds the card by this signature.
bool WorkstationCard::signaturePublished() const
{
    static constexpr uint8_t kAtlk[4] = { 'A', 'T', 'L', 'K' };
    for (int i = 0; i < 4; ++i)
        if (ram_[kSharedPage + kPageSignature + i] != kAtlk[i]) return false;
    return true;
}

// The host's 1 KB window. [C] 341-0358-A, both CPUs' code:
//   - $D511 (card) turns a card address into the host's: $C800 + the low ten
//     bits, and puts address >> 10 in $4176; the host copies that byte to
//     $C0n0 ($CFA1, then $Cn8D) before the block move through $C8xx-$CBxx.
//   - $C0n0 = $50 shows card $4000: the host's $C96B/$C96C queue and $C974
//     (file $C935-$C9B5) are the card's $416B/$416C, $4174 ($D08C, $D0CD).
//   - $C0n0 = 0 shows page 0: the diagnostics' host code, put at card $0300,
//     runs at $CB00 and stores to $CAE5, the card's $02E5 (file $0172, $01AB).
//   - $71, written on entry, is $C400. $C0n1 only ever gets $71: $CC00 fixed.
// [F] Bit 6 (set in $50, $40, $71, clear in $10): no effect on the page.
uint16_t WorkstationCard::windowAddress(uint16_t offset) const
{
    return static_cast<uint16_t>(((latch_[kHostWindowLatch] & 0x3F) << 10) | (offset & 0x03FF));
}

uint8_t WorkstationCard::expansionRomRead(uint16_t offset)
{
    uint8_t v = 0xFF;
    peekExpansionRom(offset, v);
    return v;
}

void WorkstationCard::expansionRomWrite(uint16_t offset, uint8_t v)
{
    if (!romLoaded_ || (offset & 0x0400)) return;
    const uint16_t addr = windowAddress(offset);
    if (addr < kRamBytes) ram_[addr] = v;
}

bool WorkstationCard::peekSlotRom(uint8_t low8, uint8_t& out) const
{
    if (!romLoaded_) return false;
    out = ram_[hostPage() + low8];
    return true;
}

bool WorkstationCard::peekExpansionRom(uint16_t offset, uint8_t& out) const
{
    if (!romLoaded_) return false;
    if (offset & 0x0400) { out = rom_[kExpansionRomOffset + (offset & 0x07FF)]; return true; }
    const uint16_t addr = windowAddress(offset);
    if (addr < kRamBytes)     out = ram_[addr];
    else if (addr >= 0x8000)  out = rom_[addr];   // the upper half: address = file offset
    else                      out = 0xFF;         // [F] the card's I/O, seen by the host
    return true;
}

// $C0n0-$C0nF. $C0n0 is the window page (windowAddress). The rest the dump
// does NOT settle — see the header. Recording them is what a future session
// needs; inventing a response would be worse than $FF.
uint8_t WorkstationCard::deviceSelectRead(uint8_t low4)
{
    if (strobes_.size() < 4096)
        strobes_.push_back({ low4, 0xFF, false });
    return 0xFF;
}

void WorkstationCard::deviceSelectWrite(uint8_t low4, uint8_t v)
{
    if (strobes_.size() < 4096)
        strobes_.push_back({ low4, v, true });
    if (low4 == 0x0) latch_[kHostWindowLatch] = v;
    if (low4 == 0xF && (v & 0x10)) {             // the host's acknowledge
        latch_[0xB] = static_cast<uint8_t>(latch_[0xB] & ~kHostIrqBit);
        updateHostIrq();
    }
}

// The card's interrupt to the Apple II, which ends an asynchronous AppleTalk call.
// [A] markadev trace, sheet 1: U11 pin 47 -> 7405 -> edge pin 30 (/IRQ).
// [C] 341-0358-A $C51D sets $7B00 bit 2 and waits; the host's $Cn19 routine
// ($CE6F-$CE76) writes $C0nF with bit 4 set, then clear. That these two bits are
// what drives and releases the pin is inferred from the ROM. [F] Level or edge.
void WorkstationCard::updateHostIrq() { assertIrq((latch_[0xB] & kHostIrqBit) != 0); }

// ─────────────────────────────────────────────────────────────────────────
//  Snapshot
// ─────────────────────────────────────────────────────────────────────────

void WorkstationCard::appendSnapshotState(std::vector<uint8_t>& out) const
{
    if (!romLoaded_ || !cardCpu_) return;

    byteio::putU32(out, kSnapshotMagic);
    byteio::putU8 (out, kSnapshotVersion);

    // The card's whole volatile state: its RAM, its CPU, its latches, its
    // timer, and the SCC's own blob appended at the end. The ROM is not
    // state.
    out.insert(out.end(), ram_.begin(), ram_.end());

    byteio::putU16(out, cardCpu_->getProgramCounter());
    byteio::putU8 (out, cardCpu_->getAccumulator());
    byteio::putU8 (out, cardCpu_->getXRegister());
    byteio::putU8 (out, cardCpu_->getYRegister());
    byteio::putU8 (out, cardCpu_->getStatusRegister());
    byteio::putU8 (out, cardCpu_->getStackPointer());
    byteio::putU8 (out, cardCpu_->haltCode());

    for (uint8_t v : latch_) byteio::putU8(out, v);
    byteio::putU32(out, static_cast<uint32_t>(romBase_));
    byteio::putU32(out, static_cast<uint32_t>(timerAcc_));
    byteio::putU8 (out, timerFlag_ ? 1 : 0);
    byteio::putU8 (out, entropy_);
    byteio::putU8 (out, postFailed_ ? 1 : 0);
    byteio::putU8 (out, sccInt_ ? 1 : 0);
    byteio::putU64(out, sccAcc_);
    scc_.appendSnapshot(out);
}

void WorkstationCard::loadSnapshotState(const uint8_t* data, std::size_t len)
{
    if (!romLoaded_ || !cardCpu_ || !data) return;

    // A slot can hold a different card than it did when the snapshot was
    // taken, so a foreign, short or newer blob is ignored rather than
    // trusted — `Reader::has` is what makes every read below safe.
    byteio::Reader r(data, len);
    if (!r.has(5)) return;
    if (r.u32() != kSnapshotMagic) return;
    // Version gate, not an equality test — same shape as `TranswarpCard`
    // (`:315-316`) and `NoSlotClock` (`:231-232`). A NEWER blob is refused
    // because its tail is unknown; anything at or below the current version
    // is read, because the fixed part below has never changed shape (the
    // card shipped at v2 and has written nothing else). Strict equality
    // meant that the day someone appends a field and bumps the constant,
    // every blob already in the rewind ring would be dropped *silently* —
    // the card would come back with stale RAM and a stale 65C02 while the
    // rest of the machine rewound. Any future field must be gated on
    // `version >= 3` here, the way Transwarp gates `displaced_`.
    const uint8_t version = r.u8();
    if (version == 0 || version > kSnapshotVersion) return;
    constexpr std::size_t kFixedBytes = kRamBytes + 2 + 5 + 1 + 16 + 4 + 4 + 3 + 1 + 8;
    if (!r.has(kFixedBytes)) return;
    // The SCC is the only variable-length section. Its parser commits
    // atomically, so let it refuse a malformed tail BEFORE replacing any
    // RAM/CPU/latch state. The fixed section above has no remaining failure
    // paths. Its callback may republish IRQ here; no card CPU runs during
    // restore, and the complete restored IRQ is published again below.
    const std::size_t sccOffset = r.pos + kFixedBytes;
    if (!scc_.restoreSnapshot(data + sccOffset, len - sccOffset)) return;
    const bool restoredSccInt = sccInt_;

    std::memcpy(ram_.data(), data + r.pos, kRamBytes);
    r.pos += kRamBytes;

    cardCpu_->setProgramCounter(r.u16());
    cardCpu_->setAccumulator(r.u8());
    cardCpu_->setXRegister(r.u8());
    cardCpu_->setYRegister(r.u8());
    cardCpu_->setStatusRegister(r.u8());
    cardCpu_->setStackPointer(r.u8());
    cardCpu_->setHaltCode(r.u8());

    for (auto& v : latch_) v = r.u8();
    romBase_ = r.u32();
    if (romBase_ != 0x0000 && romBase_ != 0x8000) romBase_ = 0x8000;
    // Clamp: `timerAcc_` is consumed by `while (timerAcc_ >= period)
    // timerAcc_ -= period;`. A restored NEGATIVE value (the field is signed
    // and the blob is a raw u32) never satisfies that test, so the card's
    // ~1 ms tick — and with it the LocalTalk timer IRQ — stalled for good.
    // (A blob saved while the period was 1020 holds a value below 2048, so
    // it loads as it is.)
    // An absurdly large one spins that loop for millions of iterations
    // inside one advanceCycles.
    timerAcc_   = static_cast<int>(r.u32());
    if (timerAcc_ < 0 || timerAcc_ >= kTimerPeriodCycles) timerAcc_ = 0;
    // Not in the blob: it is at most one instruction of card time plus one
    // slice's SCC waits (kMaxCpuDebt), and the format is frozen at v2. A
    // file starts it at zero; a session puts its own back after this, and a rewind frame the one it recorded
    // (loadReplayPacing), so a replay runs the card's 65C02 as the run it
    // repeats did.
    cpuDebt_    = 0;
    timerFlag_  = r.u8() != 0;
    entropy_    = r.u8();
    postFailed_ = r.u8() != 0;

    (void)r.u8(); // legacy redundant SCC line; the chip's restored output wins
    sccInt_ = restoredSccInt;
    // Same shape: the live invariant is `sccAcc_ < cpuClockHz_` (it is a
    // remainder, `sccAcc_ %= cpuClockHz_`). A blob carrying more than that
    // makes the very next `sccAcc_ / cpuClockHz_` hand the SCC a tick count
    // in the billions.
    sccAcc_ = r.u64();
    if (cpuClockHz_ == 0 || sccAcc_ >= cpuClockHz_) sccAcc_ = 0;
    updateIrqLine();
    updateHostIrq();
}

uint8_t WorkstationCard::interruptDecision() const
{
    return cardCpu_ ? static_cast<uint8_t>(static_cast<uint8_t>(cardCpu_->irqPoll()) |
                                           (cardCpu_->afterOneCycleNop() ? 4u : 0u))
                    : uint8_t{0};
}

bool WorkstationCard::setInterruptDecision(uint8_t decision)
{
    if (!cardCpu_ || decision > 6 || (decision & 3) > 2) return false;
    cardCpu_->setIrqPoll(static_cast<M6502::IrqPoll>(decision & 3));
    cardCpu_->setAfterOneCycleNop((decision & 4) != 0);
    return true;
}

void WorkstationCard::appendReplayPacing(std::vector<uint8_t>& out) const
{
    if (!romLoaded_ || !cardCpu_) return;    // no blob either: nothing runs
    const SessionPacing p = sessionPacing();
    // Out of the blob, whose format is frozen, as the first three.
    pom2::putReplayPacing(out, kPacingTag,
                          { static_cast<uint64_t>(p.cpuDebt), p.cardAcc, p.cardCycles,
                            interruptDecision() });
}

void WorkstationCard::loadReplayPacing(const uint8_t* data, std::size_t len)
{
    if (!romLoaded_ || !cardCpu_) return;
    uint64_t words[4] = {};
    if (!pom2::getReplayPacing(data, len, kPacingTag, words, 4)) return;
    // The bounds the session record keeps (SessionCardsCpu.cpp): a debt is
    // at most kMaxCpuDebt (one 65C02 instruction plus one slice's SCC
    // waits), the remainder below its divisor.
    if (words[0] > static_cast<uint64_t>(kMaxCpuDebt) || words[1] >= cpuClockHz_ ||
        words[3] > 6 || (words[3] & 3) > 2) return;
    setSessionPacing({ static_cast<int>(words[0]), words[1], words[2] });
    setInterruptDecision(static_cast<uint8_t>(words[3]));   // the cycle counter is back: M6502.h
}

} // namespace pom2
